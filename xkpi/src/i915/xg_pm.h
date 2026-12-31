/* SPDX-License-Identifier: MIT */
/*
 * The GPU's way down and up around a system sleep (xg_i915_pm.c). Two gates keep everybody else off the hardware while
 * it is down: new submissions wait at the first, and anything that asks i915 for a runtime reference at the second.
 */
#ifndef XG_PM_H
#define XG_PM_H
#include <linux/types.h>

void xg_rpm_get(void);		/* counts a user of the hardware; waits while the GPU is down */
bool xg_rpm_try_get(void);	/* the same without waiting: false while the GPU is down */
void xg_rpm_get_held(void);	/* one more for a caller that already holds one */
void xg_rpm_put(void);

int xg_exec_enter(void);	/* 0, -ERESTARTSYS on interruption, -EIO after device loss */
void xg_exec_leave(void);

void xg_revive_kick(void);	/* somebody got -EIO from a GPU that i915 gave up on: start it again, from a worker. May sleep */

#endif
