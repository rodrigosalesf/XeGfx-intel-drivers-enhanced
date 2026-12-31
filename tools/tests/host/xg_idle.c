// SPDX-License-Identifier: BSD-2-Clause
// Exercise the runtime sample with a fake primary GT. All accessors assert
// ownership, so reading a register on a parked or wedged GT fails this job.
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef unsigned long long u64;
typedef int intel_wakeref_t;
struct pci_dev { int refs; };
struct intel_rc6 { int supported, enabled; };
struct intel_uc { int guc, huc, slpc; };
struct intel_gt { struct intel_rc6 rc6; struct intel_uc uc; };
struct drm_i915_private { struct intel_gt gt; };
static struct pci_dev pci;
static struct drm_i915_private dev;
static bool open_gate, xg_pm_gone, xg_pm_is_down, attached, wedged, active;
static int users, held, ref_attempts, reads, auth;
#define READ_ONCE(x) (x)
#define to_gt(d) (&(d)->gt)
#define INTEL_RC6_RES_RC6 1
static bool xg_exec_try_enter(void) { if (!open_gate) return false; users++; return true; }
static void xg_exec_leave(void) { assert(users == 1 && !held && !pci.refs); users--; }
static struct drm_i915_private *xg_pm_i915(struct pci_dev **p)
{
    assert(users && !xg_pm_gone && !xg_pm_is_down);
    if (!attached) return NULL;
    *p = &pci;
    pci.refs++;
    return &dev;
}
static void pci_dev_put(struct pci_dev *p) { assert(p == &pci && p->refs == 1 && !held); p->refs--; }
static bool intel_gt_is_wedged(struct intel_gt *gt) { assert(gt == &dev.gt); return wedged; }
static intel_wakeref_t intel_gt_pm_get_if_awake(struct intel_gt *gt)
{
    assert(!wedged && gt == &dev.gt && users && pci.refs && !held);
    ref_attempts++;
    if (!active) return 0;
    held++;
    return 17;
}
static void intel_gt_pm_put_async(struct intel_gt *gt, intel_wakeref_t ref)
{
    assert(gt == &dev.gt && held == 1 && ref == 17);
    held--;
}
static int intel_guc_is_ready(int *g) { assert(held); return *g; }
static int intel_uc_uses_guc_slpc(struct intel_uc *uc) { assert(held); return uc->slpc; }
static int intel_huc_check_status(int *h) { assert(held); ++auth; return *h; }
static u64 intel_rc6_residency_ns(struct intel_rc6 *r, int counter)
{
    assert(held && r->supported && r->enabled && counter == INTEL_RC6_RES_RC6);
    reads++;
    return 4294967329ull;
}
static u64 ktime_get(void) { return 6000000000ull; }
#define ktime_to_ns(v) (v)
#include "idle.inc"

static void sample(int error, const char *text)
{
    char buf[192] = "";
    assert(xg_i915_idle(buf, sizeof buf) == error);
    assert(!strcmp(buf, text) && !held && !pci.refs && !users);
}
int main(void)
{
    sample(-EBUSY, "");
    open_gate = xg_pm_is_down = true;
    sample(-EIO, "");
    xg_pm_is_down = false;
    xg_pm_gone = true;
    sample(-EIO, "");
    xg_pm_gone = false;
    sample(-ENODEV, "");
    attached = wedged = true;
    sample(-EIO, "");
    assert(!ref_attempts);
    wedged = false;
    sample(0, "gt 0 awake 0");
    assert(ref_attempts == 1 && !reads && !auth);
    active = true;
    dev.gt.uc = (struct intel_uc){1, 2, 1};
    sample(0, "gt 0 awake 1 now_ns 6000000000 rc6_valid 0 rc6_ns 0 guc_ready 1 slpc 1 huc 2");
    dev.gt.rc6.supported = 1;
    dev.gt.uc.huc = 0;
    sample(0, "gt 0 awake 1 now_ns 6000000000 rc6_valid 0 rc6_ns 0 guc_ready 1 slpc 1 huc 0");
    assert(!reads && auth == 2);
    dev.gt.rc6.enabled = 1;
    dev.gt.uc.huc = 1;
    sample(0, "gt 0 awake 1 now_ns 6000000000 rc6_valid 1 rc6_ns 4294967329 guc_ready 1 slpc 1 huc 1");
    dev.gt.uc = (struct intel_uc){0, -19, 0};
    sample(0, "gt 0 awake 1 now_ns 6000000000 rc6_valid 1 rc6_ns 4294967329 guc_ready 0 slpc 0 huc -19");
    assert(reads == 2 && auth == 4 && ref_attempts == 5);
    puts("PASS idle: 10 states, zero references left, no reads on sleeping hardware");
}
