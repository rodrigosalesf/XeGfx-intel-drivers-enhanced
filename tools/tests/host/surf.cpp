// SPDX-License-Identifier: BSD-2-Clause
// Live mark admission, expiry and close code on a deterministic IOLock.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
using SInt64 = long long;
using IOLock = unsigned;
static IOLock lock;
static uint64_t now;
static unsigned wakes, sleeps;
static bool ws = true, allocation = true;
static void (*callback)();
enum { kMillisecondScale = 1000000, THREAD_UNINT = 1 };
static void proc_selfname(char *s, unsigned n) { snprintf(s, n, "%s", ws ? "WindowServer" : "other"); }
static IOLock *IOLockAlloc() { return allocation ? &lock : nullptr; }
static void IOLockFree(IOLock *) {}
static bool OSCompareAndSwapPtr(void *a, void *b, void *volatile *p) {
    if (*p != a) return false;
    *p = b;
    return true;
}
static void IOLockLock(IOLock *l) { assert(l && !*l); ++*l; }
static void IOLockUnlock(IOLock *l) { assert(l && *l == 1); --*l; }
static void IOLockWakeup(IOLock *l, void *, bool one) { assert(*l && !one); ++wakes; }
static void IOLockSleepDeadline(IOLock *l, void *, uint64_t until, int kind) {
    assert(*l && kind == THREAD_UNINT && now < until);
    ++sleeps;
    IOLockUnlock(l);
    if (callback) { auto f = callback; callback = nullptr; f(); }
    else now = until;
    IOLockLock(l);
}
static void clock_interval_to_deadline(unsigned n, unsigned scale, uint64_t *out) { *out = now + (uint64_t)n * scale; }
static uint64_t mach_absolute_time() { return now; }
static void absolutetime_to_nanoseconds(uint64_t i, uint64_t *out) { *out = i; }
static void OSAddAtomic64(int n, SInt64 *p) { *p += n; }
static unsigned boosts;
static void nvXeBoostNote(uint64_t) { ++boosts; }
#define NMX_XEGFX 1
#include "surf.inc"
static bool first, second;
static unsigned mark(unsigned id, bool pending, bool *owner = &first) {
    return nvXeSurfMark(id, pending, owner);
}
static unsigned failures;
static void expect(bool ok, const char *msg) {
    if (!ok) { fprintf(stderr, "FAIL %s\n", msg); ++failures; }
}
int main() {
    ws = false;
    assert(mark(55, true));
    ws = true;
    assert(!nvXeSurfMark(0, false, nullptr));
    gSurfStrict = 1;
    assert(nvXeSurfMark(0, false, nullptr));
    gSurfPendLock = nullptr; allocation = false;
    assert(mark(1, true));
    allocation = true;
    assert(!mark(0, false));
    for (unsigned i = 1; i <= 32; ++i) assert(!mark(i, true));
    assert(!mark(1, true)); // idempotent
    expect(mark(33, true) != 0, "a full table accepted another pending surface");
    expect(!nvSurfWaitReady(2, 1), "oldest in-flight surface was evicted");
    expect(!nvSurfWaitReady(3, 1), "first wait must expire");
    expect(!nvSurfWaitReady(3, 1), "timeout released another producer's mark");
    expect(mark(3, false, &second) != 0, "unrelated client was allowed to publish");
    assert(mark(3, true, &second));
    callback = [] { assert(!mark(3, false)); };
    assert(nvSurfWaitReady(3, 1) && wakes == 1 && sleeps == 4);
    assert(!mark(55, true, &second));
    gSurfGpuOn = 0;
    assert(mark(0, false) && mark(4, true));
    assert(!nvSurfWaitReady(4, 1));
    assert(!mark(4, false) && nvSurfWaitReady(4, 1));
    gSurfGpuOn = 1;
    callback = [] { nvXeSurfClose(&first); };
    assert(!nvSurfWaitReady(5, 1));
    assert(first && mark(6, true) && nvSurfWaitReady(6, 1));
    assert(!nvSurfWaitReady(55, 1));
    nvXeSurfClose(&first);
    assert(!mark(55, false, &second));
    assert(nvSurfWaitReady(55, 1) && !lock);
    assert(gCntSurfMarks && gCntSurfWaits == 1 && gCntSurfTimeouts == 5);
    puts("PASS producer release, foreign client refusal, disable, disconnect and independent owners");
    if (failures) return 1;
    puts("PASS full table preserves 32 active marks, repeated timeouts do not imply ready");
    // A different queue closing while we sleep cannot cancel our pixels.
    first=false;
    assert(!mark(61,true));
    assert(!mark(62,true,&second));
    const auto good=gCntSurfWaits, canceled=gCntSurfCanceled;
    const auto boosted=boosts;
    callback=[] {
        nvXeSurfClose(&second);
        now+=600000;
        assert(!mark(61,false));
    };
    expect(nvSurfWaitReady(61,1),"closing another connection discarded valid pixels");
    expect(gCntSurfWaits==good+1 && gCntSurfCanceled==canceled && boosts==boosted+1,
           "boost or completion accounting included the wrong producer");
    // Cancel and reuse the same numeric ID before the old waiter resumes.
    second=false;
    assert(!mark(61,true));
    callback=[] {
        nvXeSurfClose(&first);
        assert(!mark(61,true,&second));
        assert(!mark(61,false,&second));
    };
    expect(!nvSurfWaitReady(61,1),"old waiter consumed reused identifier");
    expect(nvSurfWaitReady(61,1) && gCntSurfCanceled==canceled+1 && boosts==boosted+1,
           "cancelled frame boosted or poisoned the replacement");
    // An unrelated wakeup alone cannot pass a wait that actually timed out.
    first=false;
    assert(!mark(63,true));
    assert(!mark(64,true,&second));
    const auto timeouts=gCntSurfTimeouts;
    callback=[] { nvXeSurfClose(&second); };
    expect(!nvSurfWaitReady(63,1) && gCntSurfTimeouts==timeouts+1 &&
           gCntSurfCanceled==canceled+1 && boosts==boosted+1,"foreign close hid a timeout");
    assert(!mark(63,false));
    assert(!lock);
    if (failures) return 1;
    puts("PASS isolated queue close, same-ID reuse, deadline and boost after valid completion only");
}
