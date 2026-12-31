// SPDX-License-Identifier: BSD-2-Clause
// Optional display-only telemetry. Counts the worker's observations of
// SURFLIVE, never application FPS. No addresses, client IDs or pixel data.
#pragma once
#include <stdint.h>

namespace XePanelTime {
enum class Outcome { Failed, Copy, Unknown, Live };
struct Span {
    uint64_t request, arm, done; // monotonic ns at dispatch, before arm, at confirmation
    Outcome outcome;
};
struct Ledger {
    uint64_t last;
    uint64_t live, copied, failed, unknown, bad;
    uint64_t intervals, over1667, longGap, three, idle;
    uint64_t handoff, prepare, latch;
    uint64_t requestNs, buildNs, waitNs;

    void reset() { last = 0; }

    void observe(const Span &s) {
        const uint64_t prev = last;
        reset();
        switch (s.outcome) {
            case Outcome::Failed: ++failed; return;
            case Outcome::Copy: ++copied; return;
            case Outcome::Unknown: ++unknown; return;
            case Outcome::Live: break;
            default: ++bad; return;
        }
        if (!s.request || s.request < prev || s.arm < s.request || s.done < s.arm ||
            s.done <= prev) { ++bad; return; }
        last = s.done;
        ++live;
        if (!prev) return;
        ++intervals;
        requestNs += s.request - prev;
        buildNs += s.arm - s.request;
        waitNs += s.done - s.arm;
        // Keep both the literal 16.67 ms test and the 1.5 / 2.5 nominal
        // period buckets. Do not hide idle desktop time or call it a drop.
        const uint64_t elapsed = s.done - prev;
        if (elapsed > 16670000) ++over1667;
        if (elapsed <= 25000000) return;
        ++longGap;
        if (elapsed > 41666666) ++three;
        if (elapsed > 100000000) ++idle;
        // First boundary beyond one 60 Hz period. This locates the delay,
        // not its cause. Preparation includes GPU readiness and mapping.
        if (s.request - prev > 16666666) ++handoff;
        else if (s.arm - prev > 16666666) ++prepare;
        else ++latch;
    }
};
} // namespace XePanelTime
