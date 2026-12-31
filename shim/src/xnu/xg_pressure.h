/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef XG_PRESSURE_H
#define XG_PRESSURE_H

/* XNU osfmk/vm/vm_pageout.c and bsd/sys/event_private.h (ac9718f).
 * These are pressure levels returned by the Mach KPI, not dispatch masks.
 * Never request either of the special jetsam waits. */
struct xg_pressure_stats {
	unsigned int mode, level, samples, batches, skips, interrupted, rechecks;
	int monitor, last;
	unsigned long long scanned, gem_pages;
};

static void xg_pressure_publish(const xg_pressure_stats &);

static void
xg_pressure_run(unsigned int mode)
{
	static const unsigned long targets[] = { 0, 1024, 4096, 16384 };
	static const unsigned int backoff_ms[] = { 100, 200, 400 };
	xg_pressure_stats st = {};
	unsigned int level = 0, previous = 0, aborts = 0, retry = 0;
	boolean_t wait = FALSE;

	if (mode != 1 && mode != 2)
		return;
	st.mode = mode;
	for (;;) {
		/* The blocking form compares against the last observed level
		 * before sleeping. No timer wakeups in the normal state. */
		kern_return_t rc = mach_vm_pressure_level_monitor(wait, &level);
		if (rc == KERN_ABORTED && wait && ++aborts <= 3) {
			st.interrupted++;
			IOSleep(100);
			wait = FALSE;
			level = 0;
			continue;
		}
		if (rc != KERN_SUCCESS || level > 3) {
			if (mode == 2 && previous)
				xg_vm_pool_pressure(0);
			st.monitor = rc == KERN_SUCCESS ? KERN_INVALID_ARGUMENT : rc;
			xg_pressure_publish(st);
			return;
		}
		if (wait)
			aborts = 0;
		wait = TRUE;
		if (!st.samples || level != previous) {
			retry = 0;
			st.samples++;
			st.level = level;
			if (mode == 2 && level != previous)
				xg_vm_pool_pressure(level);
			previous = level;
		} else if (!retry) {
			continue;
		}
		if (mode == 2 && level) {
			unsigned long scanned = 0, freed = 0;
			st.last = xg_i915_reclaim(targets[level], &scanned, &freed);
			if (st.last)
				st.skips++;
			else {
				st.batches++;
				st.scanned += scanned;
				st.gem_pages += freed;
			}
			/* Only the PM gate refuses with EBUSY. No PCI reference or
			 * admission survives the call. A Mach wait for a *change*
			 * here would lose a request still pending after resume. */
			if (st.last == -EBUSY && retry < sizeof(backoff_ms) / sizeof(backoff_ms[0])) {
				st.rechecks++;
				xg_pressure_publish(st);
				IOSleep(backoff_ms[retry++]);
				wait = FALSE;
				level = 0;
				continue;
			}
			retry = 0;
		}
		xg_pressure_publish(st);
	}
}
#endif
