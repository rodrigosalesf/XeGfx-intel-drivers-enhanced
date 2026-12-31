// SPDX-License-Identifier: BSD-2-Clause
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <initializer_list>
#include <vector>

using u64 = uint64_t;
using boolean_t = int;
using kern_return_t = int;
enum { FALSE, TRUE, KERN_SUCCESS = 0, KERN_ABORTED = 14, KERN_INVALID_ARGUMENT = 4,
       KERN_NOT_SUPPORTED = 46, I915_SHRINK_UNBOUND = 1, PAGE_SHIFT = 12 };
#define READ_ONCE(x) (x)
struct drm_i915_private { struct { u64 shrink_memory; } mm; };
struct pci_dev {};
static drm_i915_private gpu;
static pci_dev dev;
static bool attached, xg_pm_gone, xg_pm_is_down, xg_exec_closed;
static unsigned refs, in, calls, releases, sleeps;
static unsigned open_on_sleep;
static std::vector<unsigned> delays;
static bool sample_after_delay;
static std::vector<unsigned long> targets;
static bool xg_exec_try_enter() {
    if (xg_exec_closed) return false;
    ++in;
    return true;
}
static void xg_exec_leave() { assert(in == 1); --in; }
static drm_i915_private *xg_pm_i915(pci_dev **p) {
    if (!attached) return nullptr;
    *p = &dev; ++refs;
    return &gpu;
}
static void pci_dev_put(pci_dev *p) { assert(p == &dev && refs == 1); --refs; }
static unsigned long i915_gem_shrink(void *ww, drm_i915_private *d, unsigned long target,
                                     unsigned long *scanned, unsigned flags) {
    assert(!ww && d == &gpu && target && flags == I915_SHRINK_UNBOUND && in == 1 && refs == 1);
    *scanned += target + 7;
    targets.push_back(target);
    return target / 2;
}
#include "reclaim.inc"

static std::vector<int> events;
static std::vector<unsigned> levels;
static int last;
static int mach_vm_pressure_level_monitor(boolean_t wait, unsigned *level) {
    assert(calls < events.size());
    if (!calls || sample_after_delay) assert(!wait && !*level);
    else assert(wait && *level == (unsigned)last);
    sample_after_delay = false;
    int value = events[calls++];
    if (value < 0) return -value;
    *level = (unsigned)value;
    last = value;
    return KERN_SUCCESS;
}
static void xg_vm_pool_pressure(unsigned level) {
    assert(level <= 3);
    levels.push_back(level);
    if (level == 0) ++releases;
}
static void IOSleep(unsigned ms) {
    // No PM admission, PCI reference or shrinker may span a resample.
    assert(!refs && !in && ms && ms <= 1000);
    delays.push_back(ms);
    sample_after_delay = true;
    if (++sleeps == open_on_sleep) xg_exec_closed = false;
}
struct xg_pressure_stats;
static void xg_pressure_publish(const xg_pressure_stats &);
#include "xg_pressure.h"
static xg_pressure_stats status;
static void xg_pressure_publish(const xg_pressure_stats &s) { status = s; }
static void run(unsigned mode, std::initializer_list<int> sequence) {
    calls = releases = sleeps = 0;
    sample_after_delay = false;
    levels.clear(); targets.clear(); delays.clear();
    events = sequence;
    status = {};
    xg_pressure_run(mode);
    assert(calls == events.size() && !refs && !in);
    assert(sleeps == status.interrupted + status.rechecks);
}

int main() {
    gpu.mm.shrink_memory = 1ull << 30;
    attached = true;
    run(0, {});
    run(3, {});
    run(1, {0, 1, 2, 3, 0, -KERN_NOT_SUPPORTED});
    assert(levels.empty() && targets.empty() && status.level == 0 && status.samples == 5);
    run(2, {0, 1, 2, 3, 0, -KERN_NOT_SUPPORTED});
    assert((targets == std::vector<unsigned long>{1024,4096,16384}));
    assert((levels == std::vector<unsigned>{1,2,3,0}));
    assert(status.gem_pages == 10752 && status.scanned == 21525 && status.batches == 3);
    assert(status.monitor == KERN_NOT_SUPPORTED && releases == 1);
    puts("PASS disabled, unknown, observation and three event-driven reclaim levels");

    run(2, {2, -KERN_ABORTED, 2, 3, 9});
    assert((targets == std::vector<unsigned long>{4096,16384}));
    assert((levels == std::vector<unsigned>{2,3,0}));
    assert(sleeps == 1 && status.monitor == KERN_INVALID_ARGUMENT);
    run(2, {1, -KERN_NOT_SUPPORTED});
    assert(levels.back() == 0 && status.monitor == KERN_NOT_SUPPORTED);
    run(2, {2, -KERN_ABORTED, 2, -KERN_ABORTED, 2, -KERN_ABORTED, 2, -KERN_ABORTED});
    assert(sleeps == 3 && status.interrupted == 3 && status.monitor == KERN_ABORTED);
    assert((levels == std::vector<unsigned>{2, 0}) && targets.size() == 1 && releases == 1);
    run(2, {-KERN_NOT_SUPPORTED});
    assert(levels.empty() && targets.empty());
    puts("PASS resampling after interruption, no duplicate budget, restore on monitor loss");

    xg_exec_closed = true;
    open_on_sleep = 1;
    run(2, {2, 2, 2, -KERN_ABORTED, 2, 0, -KERN_NOT_SUPPORTED});
    if (targets != std::vector<unsigned long>{4096} || status.batches != 1 ||
        status.skips != 1 || status.samples != 2 || sleeps != 2) {
        std::fprintf(stderr, "FAIL pressure survived PM closure: skips=%u batches=%u sleeps=%u\n",
                     status.skips, status.batches, sleeps);
        return 1;
    }
    assert((levels == std::vector<unsigned>{2,0}) && status.gem_pages == 2048);
    assert(status.interrupted == 1 && status.last == 0 && status.scanned == 4103);
    xg_exec_closed = true;
    run(2, {2, 0, -KERN_NOT_SUPPORTED});
    assert(targets.empty() && status.skips == 1 && sleeps == 1);
    xg_exec_closed = true;
    run(2, {2, 1, 0, -KERN_NOT_SUPPORTED});
    assert((targets == std::vector<unsigned long>{1024}));
    assert((levels == std::vector<unsigned>{2,1,0}) && sleeps == 1);
    xg_exec_closed = true;
    run(2, {1, -KERN_NOT_SUPPORTED});
    assert(targets.empty() && releases == 1 && status.skips == 1 && sleeps == 1);
    xg_exec_closed = true;
    open_on_sleep = 3;
    run(2, {1, 1, 1, 1, 1, 0, -KERN_NOT_SUPPORTED});
    assert((targets == std::vector<unsigned long>{1024}) && status.skips == 3 &&
           status.samples == 2 && status.batches == 1 && sleeps == 3);
    assert((levels == std::vector<unsigned>{1,0}));
    assert((delays == std::vector<unsigned>{100,200,400}) && status.rechecks == 3);
    open_on_sleep = 0;
    xg_exec_closed = true;
    run(2, {3, 3, 3, 3, 3, 3, 0, -KERN_NOT_SUPPORTED});
    assert(targets.empty() && status.skips == 4 && status.samples == 2 && sleeps == 3);
    assert(status.last == -EBUSY && status.rechecks == 3 && releases == 1);
    run(2, {3, 4});
    assert(targets.empty() && status.monitor == KERN_INVALID_ARGUMENT && releases == 1 && sleeps == 1);
    run(2, {3, 3, 3, 3, -KERN_ABORTED, 3, 0, -KERN_NOT_SUPPORTED});
    assert(targets.empty() && status.skips == 4 && sleeps == 4 && status.interrupted == 1);
    open_on_sleep = 4;
    run(2, {1, 1, 1, 1, 3, 3, 0, -KERN_NOT_SUPPORTED});
    assert((targets == std::vector<unsigned long>{16384}));
    assert(status.samples == 3 && status.skips == 5 && sleeps == 4 && status.batches == 1);
    assert((delays == std::vector<unsigned>{100,200,400,100}));
    open_on_sleep = 0;
    xg_exec_closed = true;
    run(1, {3, 3, 3, 0, -KERN_NOT_SUPPORTED});
    assert(targets.empty() && levels.empty() && !sleeps);
    puts("PASS PM gate recheck, changed or cleared pressure, terminal error and retry ceiling");

    xg_exec_closed = true;
    run(2, {1, 0, -KERN_NOT_SUPPORTED});
    assert(targets.empty() && status.skips == 1 && !refs && !in);
    xg_exec_closed = false;
    xg_pm_gone = true;
    run(2, {3, -KERN_NOT_SUPPORTED});
    assert(targets.empty() && status.skips == 1 && !sleeps);
    xg_pm_gone = false;
    xg_pm_is_down = true;
    run(2, {2, 0, -KERN_NOT_SUPPORTED});
    assert(targets.empty() && status.skips == 1 && !refs && !in);
    assert(!sleeps && status.last == -EIO);
    xg_pm_is_down = false;
    attached = false;
    run(2, {2, -KERN_NOT_SUPPORTED});
    assert(targets.empty() && status.skips == 1 && !sleeps && status.last == -ENODEV);
    attached = true;
    gpu.mm.shrink_memory = 16u << PAGE_SHIFT;
    run(2, {3, -KERN_NOT_SUPPORTED});
    assert(targets.size() == 1 && targets.front() == 16 && status.gem_pages == 8);
    gpu.mm.shrink_memory = 0;
    run(2, {2, -KERN_NOT_SUPPORTED});
    assert(targets.empty() && status.gem_pages == 0);
    puts("PASS closed PM gate, gone or absent GPU, bounded target and no candidates");
    return 0;
}
