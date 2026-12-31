// SPDX-License-Identifier: BSD-2-Clause
// Host model. The gate and the order of restoring the device come from xg_i915_pm.c.
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
typedef long long ktime_t;
typedef int atomic_t;
#define XG_RPM_DOWN (-(1 << 30))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
#define likely(x) (x)
#define unlikely(x) (x)
#define smp_mb() ((void)0)
#define smp_mb__after_atomic() ((void)0)
#define atomic_read(p) (*(p))
#define atomic_inc(p) (++*(p))
#define atomic_dec_and_test(p) (--*(p)==0)
#define atomic_sub(n,p) (*(p)-=(n))
#define atomic_try_cmpxchg(p,o,n) ((*(p)==*(o)) ? (*(p)=(n), true) : (*(o)=*(p), false))
#define current ((void *)1)
#define wait_event(q,ok) assert(ok)
#define wait_event_killable(q,ok) ((ok) ? 0 : -EINTR)
#define wake_up_all(q) (++*(q))
static int xg_pm_wq, xg_exec_drain, xg_rpm_drain;
static atomic_t xg_rpm_users, xg_exec_in;
static int xg_exec_closed;
static void *xg_pm_owner;
static bool xg_pm_is_down, xg_pm_gone;
#include "gates.inc"

struct pci_dev { int refs; };
struct i915_ggtt { void (*invalidate)(struct i915_ggtt *); };
struct intel_gt { struct i915_ggtt *ggtt; struct { unsigned flags; } reset; };
struct drm_i915_private { struct intel_gt gt[2]; int uncore; };
static struct drm_i915_private device;
static struct pci_dev pci;
static struct {
    unsigned changed, checked, rewritten, alive_ms, lost, wedged, ups, down_ms, up_ms, ranges;
    int err;
} xg_pm_st;
static int locked, reads, answer, delay_ms, retry, wedge, closed, dropped, failures;
static ktime_t now;
static char seq[64];
static void step(char op)
{
    size_t len = strlen(seq);
    assert(len + 1 < sizeof seq && locked && pci.refs == 1);
    if (op != 'r') assert(xg_exec_closed && xg_pm_owner == current);
    seq[len] = op;
    seq[len+1] = 0;
}
static struct drm_i915_private *xg_pm_i915(struct pci_dev **p)
{
    *p = &pci;
    pci.refs++;
    return &device;
}
#define mutex_lock(p) (assert(!locked), locked=1)
#define mutex_unlock(p) (assert(locked), locked=0)
#define to_gt(d) (&(d)->gt[0])
#define for_each_gt(t,d,i) for ((i)=0; (i)<2 && ((t)=&(d)->gt[i]); (i)++)
#define __iomem
#define GEN11_GFX_MSTR_IRQ 3
#define I915_WEDGED 0
#define set_bit(n,p) (*(p)|=1u<<(n))
static void pci_dev_put(struct pci_dev *p) { assert(!locked && p == &pci); p->refs--; }
static void *intel_uncore_regs(int *reg) { return reg; }
static unsigned raw_reg_read(void *p, int reg)
{
    assert(p == &device.uncore && reg == GEN11_GFX_MSTR_IRQ && locked && xg_exec_closed);
    return ++reads >= answer ? 0 : ~0u;
}
static ktime_t ktime_get(void) { return now; }
static ktime_t ktime_ms_delta(ktime_t a, ktime_t b) { return a-b; }
static void usleep_range(unsigned a, unsigned b) { assert(a <= b); now += delay_ms; }
static void pci_set_master(struct pci_dev *p) { assert(p == &pci); step('M'); }
static void intel_gt_resume_early(struct intel_gt *gt) { step(gt == &device.gt[0] ? 'a' : 'b'); }
static int xg_ggtt_restore(struct i915_ggtt *g) { assert(g == device.gt[0].ggtt); step('G'); return 3; }
static void setup_private_pat(struct intel_gt *gt) { step(gt == &device.gt[0] ? 'c' : 'd'); }
static void invalidate(struct i915_ggtt *g) { assert(g == device.gt[0].ggtt); step('I'); }
static void intel_ggtt_restore_fences(struct i915_ggtt *g) { assert(g == device.gt[0].ggtt); step('F'); }
static void intel_irq_resume(struct drm_i915_private *d) { assert(d == &device); step('Q'); }
static void xg_vblank_resume(void) { step('V'); }
static void i915_gem_resume(struct drm_i915_private *d)
{
    step('R');
    // The PM owner can get the hardware, but ordinary submissions must wait.
    xg_rpm_get();
    xg_rpm_put();
    closed = xg_exec_enter() == -EINTR;
    for (int i = 0; i < 2; ++i) if (wedge & (1<<i)) d->gt[i].reset.flags = 1;
}
static void intel_clock_gating_init(struct drm_i915_private *d) { assert(d == &device); step('C'); }
static bool intel_gt_is_wedged(struct intel_gt *gt) { return gt->reset.flags != 0; }
static void xg_ggtt_forget(void) { step('X'); ++dropped; }
static void xg_revive_kick(void) { assert(!xg_exec_closed && !xg_pm_owner); ++retry; step('r'); }
#include "up.inc"

static void fresh(void)
{
    static struct i915_ggtt g = {invalidate};
    memset(&device, 0, sizeof device);
    device.gt[0].ggtt = &g;
    memset(&xg_pm_st, 0, sizeof xg_pm_st);
    xg_pm_st.ranges = 4;
    xg_exec_closed = 1;
    xg_pm_is_down = true;
    xg_pm_gone = false;
    xg_rpm_users = XG_RPM_DOWN;
    xg_pm_wq = reads = retry = wedge = closed = dropped = 0;
    now = 30000;
    answer = 1;
    delay_ms = 3;
    seq[0] = 0;
}
static void check(const char *name, bool ok)
{
    printf("%s %s\n", ok ? "ok" : "FAIL", name);
    failures += !ok;
}
static void balance(void)
{
    assert(!locked && !xg_exec_in && !pci.refs && !xg_rpm_users && !xg_pm_owner);
    assert(!xg_pm_is_down && !xg_exec_closed && xg_pm_wq == 1 && dropped == 1);
}
int main(void)
{
    fresh();
    answer = 5;
    check("delayed response restores both GTs before GEM", xg_i915_pm_resume() == 0 &&
          !strcmp(seq, "MabGcdIFQVRCX") && closed && !retry && xg_pm_st.alive_ms == 12 &&
          xg_pm_st.changed == 3 && xg_pm_st.ups == 1);
    check("healthy device accepts new work", !xg_exec_enter());
    xg_exec_leave();
    check("a second wake is idempotent", !xg_i915_pm_resume() && reads == 5);
    balance();
    for (int mask = 1; mask <= 3; ++mask) {
        fresh();
        wedge = mask;
        check("partial or full wedge schedules one recovery", xg_i915_pm_resume() == -EIO &&
              !strcmp(seq, "MabGcdIFQVRCXr") && closed && retry == 1 && !xg_pm_gone &&
              xg_pm_st.wedged == (mask == 3 ? 2 : 1) && xg_pm_st.ups == 1);
        balance();
    }
    fresh();
    answer = 1500;
    check("last in-budget probe may still succeed", !xg_i915_pm_resume() && reads == 1500 && closed);
    balance();
    fresh();
    answer = 2000;
    check("lost PCI response never replays GGTT or GEM", xg_i915_pm_resume() == -ENXIO &&
          xg_pm_gone && xg_pm_st.lost == 1 && !xg_pm_st.ups && !retry && !strcmp(seq, "X") &&
          device.gt[0].reset.flags && device.gt[1].reset.flags && reads == 1500);
    unsigned refused = 0;
    for (int i = 0; i < 256; ++i) {
        int err = xg_exec_enter();
        if (!err) xg_exec_leave();
        if (err == -EIO) refused++;
    }
    check("all subsequent execbuffers stop before hardware after device loss", refused == 256);
    balance();
    fresh();
    delay_ms = 250; // a descheduled PM worker must not get a fresh budget per iteration
    answer = 2000;
    check("oversleep respects a 4.5 s wall-clock budget", xg_i915_pm_resume() == -ENXIO &&
          xg_pm_st.up_ms == 4500 && reads == 18 && !retry && !strcmp(seq, "X"));
    balance();
    fresh();
    delay_ms = 250;
    answer = 19;
    check("a late register response is outside the deadline", xg_i915_pm_resume() == -ENXIO &&
          reads == 18 && !strcmp(seq, "X"));
    balance();
    return failures != 0;
}
