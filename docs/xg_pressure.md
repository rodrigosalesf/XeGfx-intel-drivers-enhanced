# XNU pressure and i915 page reclaim

This is experimental kernel code. The default does not start a monitor.
On a separately qualified boot, the optional boot argument `xegfxreclaim=1`
observes changes. Mode 2 also acts on them. Other values disable the feature.
A stage 7 driver starts at most one kernel thread. Existing stage 7 unload
restrictions apply. No Mach wait runs in a VM callback or a shared workqueue.

## Policy

The thread samples the current level, then waits for a level change through
`mach_vm_pressure_level_monitor`. The argument is a Mach level, not a dispatch
event mask. The monitor can re-sample after an interrupted wait, at most three
times in a row with a 100 ms delay. A repeated level never issues a second successful batch. Invalid levels and terminal errors end monitoring and remove the
temporary pool limit. Normal operation has no periodic poll.

| Level | Temporary pool limit | GEM target in 4 KiB pages |
| --- | --- | --- |
| Normal | Configured limit | 0 |
| Warning | Quarter of configured runs | 1,024 |
| Urgent | 0 | 4,096 |
| Critical | 0 | 16,384 |

- The pool worker releases only spare chunks after taking them off its own
  lists. It stops speculative replenishment while pressure lasts. The user's
  pool settings and live buffers stay intact.
- A closed submission gate refuses the GEM pass with `-EBUSY`. If the
  pressure stayed high through resume, simply waiting for a new level
  would lose that request. In mode 2 the thread now checks the level
  again after 100, 200 and 400 ms at most. It holds no stage lock,
  PCI reference or submission admission across a delay. The gate is
  checked again before reclaim. These delays do not force a GPU wake.
- A change supersedes the deferred request. Normal pressure cancels it.
  A sleeping, absent or lost device past the gate ends that attempt with
  no retry. After success or exhaustion, the thread waits for a change.
  The suspend path drains previously accepted passes. No retry is issued
  during observation or for an empty shrinker list.
- Each nonzero transition requests at most the current shrinkable size from
  `i915_gem_shrink` with `I915_SHRINK_UNBOUND` alone. The shim advertises no
  swap. The native shrinker filters for discardable objects, skips framebuffers
  and tries object locks. There is no request to force a wake, unbind active
  mappings, wait for GPU execution or write back pages. The final eligible
  object may exceed the target. Scan length and duration are not hard limits.

## Interpreting observations

Read `sysctl debug.xegfx_pressure` on a booted candidate. `monitor` records a
Mach status, `last` the last bridge result. `samples` counts the initial
observation and changes. `batches` includes successful checks with no
candidates. `skips` counts individual refusals, including a refused retry.
`rechecks` counts deferred Mach samples scheduled after a busy gate.
They do not increase `samples` when the level remains unchanged. `scanned_pages` and `gem_pages` come from
i915. `pool_release_bytes` counts cached runs returned to IOKit by the worker
under pressure. The pool acts asynchronously. GEM pages may pass through this
same cache. Adding the counters would double count memory. Neither proves a
drop in system wired memory.

The host job `xg_pressure` runs the production loop and bridge with injected
Mach events, device state and a stand-in for the final GEM operation.
`xg_loose` exercises the production chunk worker with simulated IOKit backing,
including a live allocation across pressure changes. These tests cannot
establish the timing of XNU notifications, actual GPU object retirement or
system-wide reclaim. Qualify observation first on a recoverable test boot.
Compare level changes, GPU resets, wired memory, frame integrity and wake
latency under the same application workload before considering mode 2.

## Source references

- The Mach wait contract and level assignments were checked against
  [XNU vm_pageout.c](https://github.com/apple-oss-distributions/xnu/blob/ac9718fb1af618d5ce8678d0dc6e8a58f252216f/osfmk/vm/vm_pageout.c#L5407-L5480),
  [event_private.h](https://github.com/apple-oss-distributions/xnu/blob/ac9718fb1af618d5ce8678d0dc6e8a58f252216f/bsd/sys/event_private.h#L329)
  and [Mach exports](https://github.com/apple-oss-distributions/xnu/blob/ac9718fb1af618d5ce8678d0dc6e8a58f252216f/config/Mach.exports)
  (APSL 2.0, interface reference only).
- FreeBSD routes low memory notifications through its
  [LinuxKPI shrinker adapter](https://github.com/freebsd/freebsd-src/blob/d2145e9b96448da34d3cfede24c509af6d830c92/sys/compat/linuxkpi/common/src/linux_shrinker.c) (BSD-2-Clause).
  This port uses the Mach event source and calls the existing
  [drm-kmod i915 shrinker](https://github.com/freebsd/drm-kmod/blob/c16de0f9fa84f70b9551f69fde837a7f3a73c0e9/drivers/gpu/drm/i915/gem/i915_gem_shrinker.c)
  (MIT) directly. No extra kernel notifier or upstream source is imported.
