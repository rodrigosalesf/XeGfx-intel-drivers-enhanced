#!/bin/bash
# The way down before a sleep and the second chance for a GPU that i915 gave up on, with the code of xkpi/src/i915/xg_i915_pm.c as it
# is and a make-believe i915: a reference that never goes away must not hold the sleep (issue 44), and a wedged GPU must come back
# by itself, a limited number of times. The file to test may be given: test_xg_pm_down.sh <xg_i915_pm.c>
set -euo pipefail
R="$(cd "$(dirname "$0")/../.." && pwd)"; S="${1:-$R/xkpi/src/i915/xg_i915_pm.c}"; T=$(mktemp -d); trap 'rm -r "$T"' EXIT
sed -n '/^xg_pm_quiet(/,/^\/\* --- up --- \*\//p' "$S" | sed '1i\
static int
' > "$T/down.inc"
sed -n '/^\/\* --- a GPU that i915 gave up on --- \*\//,/^xg_i915_pm_down(/p' "$S" | sed '$d' | sed '$d' > "$T/revive.inc"
[ -s "$T/revive.inc" ] && HAVE=1 || HAVE=0
cp "$R/xkpi/src/i915/xg_revive.h" "$T/"
cat > "$T/t.c" <<'C'
#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "xg_revive.h"
typedef unsigned long long u64; typedef long long ktime_t; typedef struct { _Atomic int v; } atomic_t;
#define ATOMIC_INIT(x) { x }
#define atomic_read(a) atomic_load(&(a)->v)
#define atomic_set(a, x) atomic_store(&(a)->v, (x))
static int atomic_cmpxchg(atomic_t *a, int o, int n) { atomic_compare_exchange_strong(&a->v, &o, n); return o; }
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, y) ((x) = (y))
#define smp_mb() ((void)0)
#define XG_RPM_DOWN (-(1 << 30))
#define HZ 1000
#define XG_IDLE_WAIT (5 * HZ)
#ifndef ETIME
#define ETIME 62
#endif
/* time is made up: a sleep moves it on, so nothing here takes long */
static unsigned long long now_us; static unsigned long wakes;
#define jiffies ((unsigned long)(now_us / 1000))
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define TOO_LONG 180000000ull   /* the power tree panics */
static void tick(unsigned us) { now_us += us; wakes++; if (now_us > TOO_LONG) { printf("the sleep still waits after 180 s: panic\n"); exit(9); } }
#define usleep_range(a, b) tick(b)
static ktime_t ktime_get(void) { return (long long)now_us; }
#define ktime_ms_delta(a, b) (((a) - (b)) / 1000)
#define ktime_to_ms(a) ((unsigned long long)(a) / 1000)
struct pci_dev { int x; }; struct intel_wakeref { int x; }; struct ggtt { int x; };
struct drm_i915_private; struct uc { int x; };
struct intel_gt { struct drm_i915_private *i915; atomic_t user_wakeref; struct { unsigned long flags; } reset; struct intel_wakeref wakeref; struct uc uc; void *uncore; struct ggtt *ggtt; };
struct drm_i915_private { struct intel_gt gt; struct { struct intel_wakeref userfault_wakeref; } runtime_pm; void *wq; };
static struct ggtt G; static struct drm_i915_private I = { .gt = { .i915 = &I, .ggtt = &G } }; static struct pci_dev P;
#define for_each_gt(g, i, id) for ((id) = 0, (g) = &(i)->gt; (id) < 1; (id)++)
#define to_gt(i) (&(i)->gt)
#define ALL_ENGINES (~0u)
/* the make-believe GPU */
static int work_ms, leaked, wedged, reset_works, resets, ready = 1, downs_hw;
static bool intel_gt_is_wedged(struct intel_gt *g) { return wedged; }
static bool intel_gt_pm_is_awake(struct intel_gt *g) { return leaked || work_ms > 0; }
static int intel_gt_wait_for_idle(struct intel_gt *g, long t) { while (work_ms > 0 && t-- > 0) { tick(1000); work_ms--; } return work_ms > 0 ? -ETIME : 0; }
static void intel_gt_retire_requests(struct intel_gt *g) { }
static void intel_wakeref_auto(struct intel_wakeref *w, unsigned long t) { }
static void intel_wakeref_unlock_wait(struct intel_wakeref *w) { }
static void rcu_barrier(void) { }
static void flush_workqueue(void *w) { }
static void i915_gem_drain_freed_objects(struct drm_i915_private *i) { }
static void i915_gem_suspend(struct drm_i915_private *i) { while (intel_gt_pm_is_awake(&i->gt)) tick(1000); }   /* as i915's: no limit */
static void intel_gt_bind_context_set_ready(struct intel_gt *g) { ready = 1; }
static void intel_gt_bind_context_set_unready(struct intel_gt *g) { ready = 0; }
static void intel_uc_suspend(struct uc *u) { }
static int intel_gt_reset_all_engines(struct intel_gt *g) { return 0; }
static void intel_irq_suspend(struct drm_i915_private *i) { downs_hw++; }
static void intel_uncore_suspend(void *u) { }
static int save_err;
static int xg_ggtt_save(struct ggtt *g) { return save_err; }
static void pci_dev_put(struct pci_dev *p) { }
static struct drm_i915_private *xg_pm_i915(struct pci_dev **p) { *p = &P; return &I; }
static void intel_gt_set_wedged(struct intel_gt *g) { wedged = 1; }
static void intel_gt_handle_error(struct intel_gt *g, unsigned m, unsigned long f, const char *w) { resets++; tick(300000); if (reset_works && resets >= reset_works) wedged = 0; }
#define DEFINE_MUTEX(m) int m
static int held; static void mutex_lock(int *m) { if (*m) { printf("deadlock\n"); exit(8); } *m = 1; held++; } static void mutex_unlock(int *m) { *m = 0; held--; }
struct work_struct { int x; }; struct delayed_work { struct work_struct work; void (*fn)(struct work_struct *); };
static struct delayed_work *queued; static unsigned long due;
#define INIT_DELAYED_WORK(w, f) ((w)->fn = (f))
#define msecs_to_jiffies(m) (m)
static int system_unbound_wq; static void queue_delayed_work(int q, struct delayed_work *w, unsigned long d) { queued = w; due = jiffies + d; }
static void run_queue(void) { while (queued) { struct delayed_work *w = queued; queued = NULL; if (due > jiffies) tick((unsigned)(due - jiffies) * 1000); w->fn(&w->work); } }
static DEFINE_MUTEX(xg_pm_lock); static atomic_t xg_rpm_users, xg_exec_in; static int xg_exec_closed; static void *xg_pm_owner; static bool xg_pm_is_down, xg_pm_gone;
static void *current = &P; static unsigned int xg_pte_ranges; static u64 xg_pte_pages;
static struct { unsigned downs, ups, refused, lost, wedged, revived, unrevived; int err; unsigned down_ms, up_ms, alive_ms, ranges, changed; u64 pages; } xg_pm_st;
static void xg_gates_open(void) { xg_pm_owner = NULL; if (atomic_read(&xg_rpm_users) < 0) atomic_store(&xg_rpm_users.v, 0); xg_exec_closed = 0; }
void xg_revive_kick(void);
#define printf(...) (quiet ? 0 : fprintf(stdout, __VA_ARGS__))
static int quiet = 1;
static int drop_exec, drop_rpm, drain_sleeps;
#define time_after_eq(a,b) ((long)((a) - (b)) >= 0)
#define wait_event_timeout(q, cond, ticks) ({ \
    long budget = (ticks); \
    if (!(cond)) { \
        drain_sleeps++; \
        if (drop_exec && atomic_read(&xg_exec_in)) { tick(4000); atomic_set(&xg_exec_in,0); } \
        else if (drop_rpm && atomic_read(&xg_rpm_users)) { tick(4000); atomic_set(&xg_rpm_users,0); } \
        else tick((unsigned)budget * 1000); \
    } \
    (cond) ? 1L : 0L; })
#include "down.inc"
#if HAVE
#include "revive.inc"
#endif
#undef printf
static int bad; static void ve(const char *n, bool ok) { printf("%s %s\n", ok ? "ok" : "FAIL", n); bad |= !ok; }
static void fresh(void) { now_us = 0; wakes = 0; drain_sleeps = drop_exec = drop_rpm = save_err = 0;
    atomic_set(&xg_rpm_users,0); atomic_set(&xg_exec_in,0); work_ms = leaked = wedged = reset_works = resets = 0; xg_pm_is_down = false; xg_gates_open(); ready = 1; }
int main(int c, char **v) {
    fresh(); work_ms = 300; ve("ordinary work ends, then the GPU goes down", xg_i915_pm_suspend(0) == 0 && xg_pm_is_down && !held);
    if (c > 1) { fresh(); leaked = 1; const int e = xg_i915_pm_suspend(0); ve("a reference that never goes: refused in under 20 s, and the gates open again", e == -ETIME && now_us < 20000000 && !xg_pm_is_down && !xg_exec_closed && ready && !held); return bad; }
    fresh(); atomic_set(&xg_exec_in,1);
    ve("stalled submission times out in one bounded wait", xg_i915_pm_suspend(0) == -EBUSY &&
       now_us == 5000000 && wakes == 1 && drain_sleeps == 1 && !xg_exec_closed && ready && !held);
    fresh(); atomic_set(&xg_rpm_users,1);
    ve("runtime reference times out and rolls back the parked bind context", xg_i915_pm_suspend(0) == -EBUSY &&
       now_us == 1000000 && wakes == 1 && drain_sleeps == 1 && !xg_exec_closed && ready && !held &&
       atomic_read(&xg_rpm_users) == 1 && xg_pm_owner == NULL);
    fresh(); atomic_set(&xg_exec_in,1); atomic_set(&xg_rpm_users,1); drop_exec = drop_rpm = 1;
    ve("last leave wakes both drains", xg_i915_pm_suspend(0) == 0 && now_us == 8000 &&
       drain_sleeps == 2 && xg_pm_is_down && xg_exec_closed && !held);
    fresh(); save_err = -ENOMEM; int hw = downs_hw;
    ve("failed GGTT snapshot reopens both gates before firmware or IRQ suspension",
       xg_i915_pm_suspend(0) == -ENOMEM && !xg_pm_is_down && !xg_exec_closed && ready && !held &&
       xg_pm_owner == NULL && !atomic_read(&xg_rpm_users) && downs_hw == hw);
    fresh(); work_ms = 60000; ve("work that does not end: refused", xg_i915_pm_suspend(0) == -ETIME && !xg_pm_is_down && !xg_exec_closed);
    fresh(); wedged = 1; ve("a GPU that was given up goes down, for the way up to start it", xg_i915_pm_suspend(0) == 0 && xg_pm_is_down);
#if HAVE
    fresh(); xg_pm_gone = true; ve("one that does not answer at all does not", xg_i915_pm_suspend(0) == -EIO && !xg_pm_is_down); wedged = 1; xg_revive_kick(); run_queue(); ve("nor is it started again", resets == 0); xg_pm_gone = false;
    memset(&xg_rv, 0, sizeof xg_rv);
    fresh(); reset_works = 1; xg_i915_wedge(); xg_revive_kick(); xg_revive_kick(); run_queue(); ve("a hung program with the GPU in order: no try is used up", (xg_revive_kick(), run_queue(), xg_rv.tries == 1 && resets == 1));
    fresh(); memset(&xg_rv, 0, sizeof xg_rv); xg_pm_st.revived = 0; reset_works = 1; xg_i915_wedge(); xg_revive_kick(); xg_revive_kick(); run_queue(); ve("given up: back with one reset, however many ask", !wedged && resets == 1 && xg_pm_st.revived == 1 && !held);
    fresh(); memset(&xg_rv, 0, sizeof xg_rv); reset_works = 3; xg_i915_wedge(); run_queue(); ve("the third try works, 25 s later", !wedged && resets == 3 && now_us >= 25000000 && now_us < 30000000);
    fresh(); memset(&xg_rv, 0, sizeof xg_rv); xg_i915_wedge(); run_queue(); for (int i = 0; i < 1000; i++) { xg_revive_kick(); run_queue(); } ve("one that stays dead is left alone after three", wedged && resets == 3);
    const unsigned long long t = now_us; now_us = 0; xg_rv.first = 0; now_us = t; for (int i = 0; i < 11; i++) { now_us += 60000000; if (now_us > 170000000) now_us = 170000000; }
    ve("ten minutes later there are tries again", xg_revive_next(&xg_rv, 700000, 3) == 0);
    fresh(); memset(&xg_rv, 0, sizeof xg_rv); xg_revive_max = 0; xg_i915_wedge(); run_queue(); ve("0 turns it off", wedged && resets == 0); xg_revive_max = 3;
    fresh(); memset(&xg_rv, 0, sizeof xg_rv); reset_works = 1; xg_i915_wedge(); xg_pm_is_down = true; run_queue(); ve("not in the middle of a sleep", resets == 0);
#else
    ve("a GPU that was given up is started again", false);
#endif
    return bad;
}
C
clang -O1 -Wno-everything -DHAVE=$HAVE -I"$T" "$T/t.c" -o "$T/t"
r=0; "$T/t" || r=1; "$T/t" leak || r=1; exit $r
