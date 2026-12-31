// SPDX-License-Identifier: BSD-2-Clause
// eDP flip completion policy. The IRQ is a reason to look at SURFLIVE, never
// proof that an IOSurface was presented. No OS types so the race tests use
// the same wait loop as the real framebuffer.
#pragma once
#include <stdint.h>

namespace XifbPacing {
constexpr unsigned NativeW = 1920, NativeH = 1080;
constexpr uint64_t End = 1ull << 32;

// xgWaitPlane60 returns success only when the worker should consume the
// status. A missing selector in an older framebuffer takes the legacy wait.
enum Status : uint32_t { Declined = 0, Confirmed = 1, Interrupted = 2, Unconfirmed = 3 };
template<class Legacy>
inline bool confirmed(uint32_t status, Legacy legacy) {
    if (status == Declined) return legacy();
    return status == Confirmed;
}

// Display 13: BGRA rows and Y tiles can have exactly the same byte pitch.
// Neither pitch nor padding proves a modifier. The current resident returns
// a GGTT mapping of the data, never a display page table (DPT).
enum class Layout { Linear, Y, Unknown };
struct Geometry {
    uint32_t units;       // PLANE_STRIDE units, not bytes
    uint64_t bytes;       // includes the last complete tile row
    bool needsDpt;
};
inline Geometry geometry(Layout layout, unsigned pitch) {
    if (pitch < NativeW * 4 || pitch > 0x7ffu * 64) return {};
    if (layout == Layout::Linear && !(pitch % 64))
        return {pitch / 64, uint64_t(pitch) * NativeH, false};
    if (layout == Layout::Y && !(pitch % 128))
        return {pitch / 128, uint64_t(pitch) * ((NativeH + 31u) & ~31u), true};
    return {};
}
inline bool dataMapping(Layout layout, uint64_t off, unsigned pitch, uint64_t bytes) {
    const auto g = geometry(layout, pitch);
    return g.units && !g.needsDpt && g.bytes <= bytes && !(off & 0x3ffffu) &&
           off <= End - g.bytes;
}

struct Mode {
    uint32_t htotal, vtotal, vblank, source, plane, size, offset, psr, psr2, fbc;
    bool eligible(uint32_t pixelHz) const {
        // Full RGB plane, no scaling, rotation, flips, decompression or
        // alternative tiling. The origin and vblank must match the timing.
        constexpr uint32_t mask = 0x80000000u | 0x0f800000u | (1u << 20) |
                                  (1u << 15) | (7u << 10) | 0x313u;
        const uint32_t ht = (htotal >> 16) + 1, vt = (vtotal >> 16) + 1;
        const uint64_t clocks = uint64_t(ht) * vt;
        return (htotal & 65535) == NativeW-1 && (vtotal & 65535) == NativeH-1 &&
               ht > NativeW && vt > NativeH && vblank == vtotal &&
               pixelHz >= clocks * 59 && pixelHz <= clocks * 61 &&
               source == ((NativeW-1) << 16 | (NativeH-1)) &&
               size == ((NativeH-1) << 16 | (NativeW-1)) && !offset &&
               (plane & mask) == 0x84000000u && !((psr | psr2 | fbc) >> 31);
    }
};

enum class Sample { Pending, Live, Cancelled };
enum class Result { Immediate, Edge, Late, Deadline, Cancelled };

// One deadline for the entire transaction. A write made during blanking
// can miss the current latch. Allow another edge, but never restart the
// deadline or depend on the scanline advancing. Recheck even on timeout.
template<class IO>
inline Result wait(IO &io, uint64_t deadline) {
    for (unsigned n = 0; n < 2; ++n) {
        const uint32_t seen = io.sequence();
        const Sample s = io.sample();
        if (s == Sample::Cancelled) return Result::Cancelled;
        if (s == Sample::Live) return n ? Result::Edge : Result::Immediate;
        if (!io.park(seen, deadline)) break;
        // The IRQ can precede the visible address by a few microseconds.
        // Bound the polling cost to 4 x 20 us per wake, then sleep again.
        for (unsigned i = 0; i < 4; ++i) {
            const Sample after = io.sample();
            if (after == Sample::Cancelled) return Result::Cancelled;
            if (after == Sample::Live) return Result::Edge;
            io.delay();
        }
    }
    const Sample last = io.sample();
    if (last == Sample::Live) return Result::Late;
    return last == Sample::Cancelled ? Result::Cancelled : Result::Deadline;
}
} // namespace XifbPacing
