// SPDX-License-Identifier: MIT
// Fixed-clock arithmetic for a larger desktop on Display 13. One linear
// 32-bit plane and a 256 px cursor. The caller qualifies the hardware,
// scaler, timing, DDB layout and actual running clock before using a plan.
#pragma once
#include "xifb_cdclk.h"
#include "xifb_wm.h"

namespace XifbHiDPI13 {
// ADL-P/H/N and RPL-P/H/U, from the i915 display 13 device lists.
// Explicitly leave ADL-S/RPL-S and unrecognized IDs on the old path.
static inline bool knownDevice(uint16_t id)
{
    switch (id) {
        case 0x4626: case 0x4628: case 0x462a: case 0x46a0: case 0x46a1: case 0x46a2:
        case 0x46a3: case 0x46a6: case 0x46a8: case 0x46aa:
        case 0x46b0: case 0x46b1: case 0x46b2: case 0x46b3:
        case 0x46c0: case 0x46c1: case 0x46c2: case 0x46c3:
        case 0x46d0: case 0x46d1: case 0x46d2: case 0x46d3: case 0x46d4:
        case 0xa720: case 0xa721: case 0xa7a0: case 0xa7a1: case 0xa7a8:
        case 0xa7a9: case 0xa7aa: case 0xa7ab: case 0xa7ac: case 0xa7ad:
            return true;
        default: return false;
    }
}

// Read-only subset of adlp_cdclk_table. The low step divides the VCO
// by three, not two. Independently check the clock reported in CDCLK_CTL.
static inline uint32_t fixedClock(uint32_t dssm, uint32_t pll, uint32_t ctl)
{
    if ((pll >> 30) != 3) return 0;
    const uint32_t ref = xifbCdclkRef(dssm), ratio = pll & 0xffu;
    const uint32_t div = (ctl >> 22) & 3u;
    static const uint8_t ratios[3][5] = {
        {22, 16, 26, 46, 54}, {27, 20, 32, 58, 68}, {14, 10, 16, 29, 34}
    };
    if (!ref || div > 1) return 0;
    const unsigned row = ref == 24000 ? 0 : ref == 19200 ? 1 : 2;
    for (unsigned i = 0; i < 5; ++i) {
        if (ratio != ratios[row][i] || div != (i == 0 ? 1u : 0u)) continue;
        const uint32_t khz = ref * ratio / (div ? 3 : 2);
        return (ctl & 0x7ffu) == xifbCdclkDecimal(khz) ? khz : 0;
    }
    return 0;
}

struct Panel {
    uint32_t width, height, htotal, pixelKHz, cdclkKHz;
    uint32_t planeBlocks, cursorBlocks;  // disjoint shares, in 512-byte blocks
    uint32_t latencyUs[6], sagvUs;       // normalized, zero ends the list
};

struct Pair { uint32_t plane, cursor; };
struct Plan {
    uint32_t minCdclkKHz, count;
    Pair levels[6], sagv;              // SAGV is separate, never a seventh level
};

static inline bool pair(const Panel &p, uint32_t width, uint32_t rate,
                        uint32_t us, uint32_t maxLines, Pair &out)
{
    const XifbWm plane = xifbWmLevel(width, p.htotal, rate, us, maxLines);
    const XifbWm cursor = xifbWmLevel(256, p.htotal, rate, us, maxLines);
    if (!plane.need || plane.need > p.planeBlocks || !cursor.need || cursor.need > p.cursorBlocks)
        return false;
    out = {xifbWmReg(plane), xifbWmReg(cursor)};
    return true;
}

// Conservative subset of larger modes: exact aspect, at most 2x per
// axis. Bound the inputs before using the shared fixed-point helpers.
static inline bool plan(const Panel &p, uint32_t w, uint32_t h, Plan &out)
{
    out = {};
    if (!p.width || !p.height || w <= p.width || h <= p.height ||
        w > 5120 || h > 4096 || (w & 15) || (h & 1) ||
        w > 2 * p.width || h > 2 * p.height || w * p.height != h * p.width ||
        p.htotal < p.width || p.htotal > 65535 || !p.pixelKHz || p.pixelKHz > 1000000 ||
        !p.cdclkKHz || p.cdclkKHz > 1000000 || !p.planeBlocks || !p.cursorBlocks ||
        p.planeBlocks > 2048 || p.cursorBlocks > 2048 - p.planeBlocks ||
        !p.latencyUs[0] || p.latencyUs[0] > 65535 || !p.sagvUs || p.sagvUs > 65535)
        return false;

    const uint32_t rate = xifbPixelRate(p.pixelKHz, w, h, p.width, p.height);
    const uint32_t need = (rate + 1) / 2;
    if (need > p.cdclkKHz) return false;

    // Keep the larger-desktop path's conservative 31-line limit and
    // latency allowance at WM0. The separate SAGV fields allow 255 lines.
    Plan candidate{};
    candidate.minCdclkKHz = need;
    const uint32_t worst = p.latencyUs[0] + p.sagvUs;
    if (!pair(p, w, rate, worst, 255, candidate.sagv)) return false;
    for (unsigned i = 0; i < 6; ++i) {
        const uint32_t us = i ? p.latencyUs[i] : worst;
        if (!us || us > 65535 || !pair(p, w, rate, us, 31, candidate.levels[i])) break;
        ++candidate.count;
    }
    if (!candidate.count) return false;
    out = candidate;
    return true;
}
}
