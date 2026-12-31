// SPDX-License-Identifier: BSD-2-Clause
// Deterministic Mach time in ms. Run the production worker against a fake GT.
#include <cassert>
#include <cstdint>
#include <cstdio>
using SInt32 = int32_t;
using SInt64 = int64_t;
static uint64_t now = 1000, due;
static unsigned minimum = 100, writes, failed, readDelay;
static bool rejectRead, rejectWrite, inject, noMemory;
static void nvXeBoostNote(uint64_t us);
static struct thread_call { void (*fn)(void *, void *); } timer;
static int lock;
[[maybe_unused]] static int *gSurfPendLock = &lock;
[[maybe_unused]] static void IOLockLock(int *l) { assert(l && !*l); ++*l; }
[[maybe_unused]] static void IOLockUnlock(int *l) { assert(*l == 1); --*l; }
enum { kMillisecondScale = 1, kSecondScale = 1000 };
static uint64_t mach_absolute_time() { return now; }
static void clock_interval_to_absolutetime_interval(unsigned n, unsigned scale, uint64_t *v) { *v = uint64_t(n) * scale; }
static void clock_interval_to_deadline(unsigned n, unsigned scale, uint64_t *v) { *v = now + uint64_t(n) * scale; }
static void OSAddAtomic64(int n, SInt64 *p) { *p += n; }
[[maybe_unused]] static bool OSCompareAndSwap(SInt32 a, SInt32 b, volatile SInt32 *p) {
    if (*p != a) return false;
    *p = b;
    return true;
}
static thread_call *thread_call_allocate(void (*fn)(void *, void *), void *) {
    assert(!lock);
    if (noMemory) return nullptr;
    timer.fn = fn;
    return &timer;
}
static void thread_call_enter_delayed(thread_call *call, uint64_t when) {
    assert(call == &timer && !due);
    due = when;
}
static void thread_call_enter(thread_call *call) { thread_call_enter_delayed(call, now); }
static int nvXeGtMin(unsigned value, unsigned *was, unsigned *top) {
    assert(!lock);
    *was = minimum;
    *top = 1200;
    if (!value) {
        now += readDelay;
        return rejectRead;
    }
    if (rejectWrite) return 1;
    ++writes;
    minimum = value;
    // A new late frame can finish while the worker is restoring the clock.
    if (inject) { inject = false; nvXeBoostNote(5000); }
    return 0;
}
#include "boost.inc"
static void check(bool ok, const char *msg) {
    printf("%s %s\n", ok ? "ok" : "FAIL", msg);
    failed += !ok;
}
static void advance(uint64_t to) {
    assert(to >= now);
    for (unsigned i = 0; due && due <= to; ++i) {
        assert(i < 1000 && !lock);
        if (due > now) now = due;
        due = 0;
        timer.fn(nullptr, nullptr);
    }
    if (now < to) now = to;
}
static void frame() { nvXeBoostNote(5000); advance(now); }
static void rest() {
    advance(now + 12000);
    assert(!due && !gXeBoostNow && !lock);
    minimum = 100;
}
static void sustained(int hold) {
    gXeBoostHoldMs = hold;
    const auto start = now;
    frame();
    for (unsigned t = 50; t < 10000; t += 50) { advance(start + t); frame(); }
    advance(start + 9999);
    check(minimum == 1200 && gXeBoostNow == 1200, "floor remains until the limit");
    printf("hold %d ms, requested expiry %llu ms from start\n", hold, (unsigned long long)(due - start));
    advance(start + 10000);
    check(minimum == 100 && !gXeBoostNow, "restore by 10000 ms even with a late frame at 9950 ms");
    const auto count = writes;
    frame();
    check(writes == count && !due, "a frame exactly at the limit cannot extend a steady load");
    advance(now + hold + 1);
    frame();
    check(minimum == 1200, "a quiet gap admits a new animation");
    rest();
}
int main() {
    nvXeBoostNote(3999);
    check(!due && !gCntXeBoostLate, "fast composites do not queue work");
    gXeBoostOn = 0;
    frame();
    check(!due && !writes, "disabled boost leaves the GPU alone");
    gXeBoostOn = 1;
    noMemory = true;
    frame();
    noMemory = false;
    check(!due && !writes, "failed timer allocation does not raise the clock");
    rest();
    sustained(200);
    sustained(500);
    gXeBoostMaxMs = 25;
    frame();
    advance(now + 25);
    check(!due && minimum == 100, "a cap shorter than one hold wins");
    rest();
    gXeBoostMaxMs = 0;
    for (int i = 0; i < 120; ++i) { frame(); advance(now + 100); }
    check(minimum == 1200 && due, "explicit unlimited mode still works");
    rest();
    gXeBoostMaxMs = 10000;
    gXeBoostMhz = 800;
    frame();
    check(minimum == 800, "custom floor");
    minimum = 450;
    advance(now + 500);
    check(minimum == 450 && !due && !gXeBoostNow, "respect a new external minimum");
    rest();
    minimum = 0;
    frame();
    check(minimum == 0 && !gXeBoostNow && !due, "zero is the read opcode, never save it as a restore target");
    rest();
    readDelay = 550;
    const auto before = writes;
    frame();
    readDelay = 0;
    check(!due && minimum == 100 && writes == before, "a slow GT query cannot start an expired boost");
    rest();
    rejectRead = true;
    frame();
    rejectRead = false;
    check(!due && !gXeBoostNow && minimum == 100, "a failed query does not arm a floor");
    rest();
    rejectWrite = true;
    frame();
    rejectWrite = false;
    check(!due && !gXeBoostNow && minimum == 100, "a failed raise does not arm a floor");
    rest();
    frame();
    rejectWrite = true;
    advance(now + 500);
    check(due == now + 1000 && minimum == 800 && gXeBoostNow == 800, "retry a refused restore after one second");
    rejectWrite = false;
    advance(now + 1000);
    check(!due && minimum == 100 && !gXeBoostNow, "restore retry succeeds");
    rest();
    frame();
    inject = true;
    advance(now + 500);
    check(!inject && minimum == 800 && gXeBoostNow == 800 && due == now + 500,
          "a completion during restore hands a fresh deadline to the worker");
    advance(now + 500);
    check(!due && !gXeBoostNow && minimum == 100 && gCntXeBoosts && gCntXeBoostSteady, "balanced release and steady-load accounting");
    return failed ? 1 : 0;
}
