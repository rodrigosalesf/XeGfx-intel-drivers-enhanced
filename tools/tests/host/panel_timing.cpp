// SPDX-License-Identifier: BSD-2-Clause
#include <cassert>
#include <cstdio>
#include "kexts/XeGfxAccel/accel/xe_panel_timing.h"

int main() {
    using namespace XePanelTime;
    Ledger l = {};
    // Exactly one fresh pair, then three different sources of a missed
    // refresh. Stamps are in ns from the same monotonic clock.
    auto push = [&](uint64_t start, uint64_t arm, uint64_t end) {
        l.observe({start, arm, end, Outcome::Live});
    };
    push(1, 2, 100000000);
    assert(l.live == 1 && !l.intervals);
    push(100100000, 101000000, 116670000);
    assert(l.live == 2 && l.intervals == 1 && !l.over1667 && !l.longGap);
    push(134000000, 135000000, 150000000);
    push(150100000, 170000000, 183333333);
    push(184000000, 185000000, 216666666);
    assert(l.longGap == 3 && l.over1667 == 3 && l.handoff == 1 && l.prepare == 1 && l.latch == 1);
    assert(!l.three && !l.idle);
    push(217000000, 218000000, 266666666);
    push(267000000, 268000000, 400000000);
    assert(l.longGap == 5 && l.three == 2 && l.idle == 1 && l.latch == 3);
    assert(l.handoff + l.prepare + l.latch == l.longGap);
    assert(l.requestNs + l.buildNs + l.waitNs == 300000000);
    // A copy, failed arm, absent live confirmation, interrupted sample,
    // dropped sample or bad clock never manufactures a new long interval.
    l.observe({0,0,0,Outcome::Copy});
    push(450000000,450000001,451000000);
    l.observe({0,0,0,Outcome::Failed});
    push(501000000,501000001,502000000);
    l.observe({0,0,0,Outcome::Unknown});
    push(552000000,552000001,553000000);
    l.reset();
    push(603000000,603000001,604000000);
    push(603000000,604000001,605000000);
    push(703000000,704000001,705000000);
    push(803000000,802000001,805000000);
    push(903000000,907000001,905000000);
    assert(l.intervals == 6 && l.longGap == 5 && l.bad == 3);
    assert(l.copied == 1 && l.failed == 1 && l.unknown == 1);
    Ledger bounds = {};
    bounds.observe({10,20,30,Outcome::Live});
    bounds.observe({40,50,25000030,Outcome::Live});
    assert(bounds.over1667 == 1 && bounds.longGap == 0);
    bounds.observe({25000030,25000031,50000031,Outcome::Live});
    assert(bounds.longGap == 1 && bounds.latch == 1);
    puts("panel timing: phase partition, thresholds, interrupted spans and continuity OK");
}
