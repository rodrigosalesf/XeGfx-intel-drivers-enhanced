# Working on XeGfx

Start with [CONTRIBUTING.md](CONTRIBUTING.md) and the licence of the component
you are changing. Follow the ownership boundaries in [NOTICE](NOTICE). Keep
kernel imports on declared public KPIs. Preserve upstream sources and use a
shim or a compatible overlay where necessary. Record source revisions and
licences when a reference informs a change.

## Hardware and compatibility

- Check the actual GPU, panel, connector, firmware and driver ABI at the
  boundary that needs them. Keep board policy separate from common code.
  Preserve the default path on unknown hardware. A missing lab machine says
  nothing about support for its device ID.
- Use runtime feature bits, limits and formats from the active backend.
  Test both admission and refusal. A flag, selector or extension string alone
  does not demonstrate usable hardware support.
- Keep experimental kernel and display features opt-in. Separate building,
  installing, booting and qualifying a change. Avoid reading active kernel
  collections on the running XeGfx display system (I-116). Preserve a recovery
  path when doing separately authorized deployment work.

## Regression contracts

1. Read [the runner guide](tools/tests/README.md). Reproduce the problem first.
   Use independent expected values, a valid control and a failing case. Exercise
   the production path through its consumer whenever possible.
2. Keep tests that protect valid configurations. When changing expectations,
   explain which contract changed and where the protection now lives. Register
   new jobs and their prerequisites in `tools/xe_test_jobs.py`.
3. Run the affected jobs with `--require`. Verify the evidence directory.
   Investigate skipped and ignored cases, stale binaries, missing logs and
   timeouts before reporting coverage. Keep hardware runs serial and bounded.
4. Record the revision, tested boundary, OS build, device ID, image identity,
   omissions and remaining risks. Distinguish a model, a compiled kext, an
   isolated hardware client, a loaded driver and a complete sleep/wake cycle.
   A passing simulation does not qualify boot, stability or power use.

Keep machine logs, local paths, signing assets, EFI backups and captures out of
public changes. Document user-visible behavior in the relevant guide and
changelog. Use small commits with lowercase subjects.

These practices adapt the [WhateverXe-Enhanced engineering guidance](https://github.com/rodrigosalesf/WhateverXe-Enhanced/blob/d0065a4eeb30aa97c4c4746b271c9255458bb317/AGENTS.md)
to the XeGfx components and test boundaries.
