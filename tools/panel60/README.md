# Internal display laboratory

For a stale title bar after exiting fullscreen, see
[XeGfx Repaint and the two visual checks](repaint/README.md).
It is an optional user app. The measurements below run independently.

These tools measure one 46a3 Acer with an Innolux N156HGA-EA3, 6 bpc eDP and a 1920×1080 built-in primary at 60 Hz. Run from the repository root as the logged-in user, on AC power with the screen awake. Finish builds before testing. Keep the small test window visible. No recording, UI automation, global HUD, changes to power settings or display mode switches are needed.

## Build and run

Use Xcode or Command Line Tools with macOS 26 SDK. The client builds separately from the kexts. It uses the normally loaded XeGfx system bundle.

```sh
lab=$(mktemp -d)
bash tools/panel60/buildpace.sh tools/panel60/pace.m "$lab/pace"
python3 -IB tools/panel60/snapshot.py > "$lab/before.json"
python3 -IB tools/panel60/record.py "$lab/pace" "$lab/ab" pair
python3 -IB tools/panel60/analyze.py "$lab/ab/p02/frames.log"
python3 -IB tools/panel60/record.py "$lab/pace" "$lab/matrix" matrix
python3 -IB tools/panel60/record.py "$lab/pace" "$lab/windows" windows
python3 -IB tools/panel60/record.py "$lab/pace" "$lab/buffers" buffers
```

Use a fresh output directory per run. `control` and `load` run a single scene. `pair` runs both with three drawables and the latest tick. `matrix` runs five configurations in forward, then reverse order. The recorded provider UUID and executable hash should match within comparisons. Each run preserves `before.json`, `after.json`, raw `frames.log`, diagnostics and `run.json`. Only completed sets have `done.json`. Keep raw files local.

The `windows` plan runs the same moving layers alone, with one native
`NSGlassEffectView`, with repeated changes to the test window's actual
frame, and with both changes. Repeat in reverse order. These eight
runs use three drawables and the latest available tick. `glassresize`
runs just the combined scenario. Only the test window changes size,
clipping a fixed-size rendering surface. Check the observed width range,
number of distinct changes and reported accessibility preferences.
This is a controlled AppKit load, separate from Mission Control and
interactive user gestures.

The `buffers` plan holds the latest-tick policy constant and pairs two
and three drawables in the glass, resize and combined scenes. It runs
six adjacent pairs, reversing the order of each pair on its second pass.
Read `pairs.json` alongside the individual logs. Deltas are two minus three.
A lower median from just before requesting a drawable to its presentation
may coexist with unchanged or worse FPS. This includes acquisition,
submission and scheduling. It is not a measure of pointer or input latency.
The recorder requires the same boot, build, display power counters and
sampled registers across every trial of a plan. The resume check also
requires native timings, stride, layout, size and origin after the transition.

The sampler checks the adapter, display, profile, power policy and diagnostic service. Use the qualified reference visual profile with default panel power settings. It passes fixed offsets to `debug.xefb_reg`. The input selects a diagnostic register, the output reads that register. The service uses a shared selector, so keep register readers exclusive. The two additional frame counter reads cover the entire child process and include warmup. No register values are written. No physical addresses or pixels are collected.

## Interpretation

* `flat` clears the visible 640×360 CAMetalLayer. `layers` adds 28 translucent moving and resizing layers, shadows and an in-window material. Neither scene reproduces a specific system animation.
* `fresh` waits for the next CVDisplayLink callback even if one arrived during a late commit. `latest` consumes the most recent tick at most once. The 2/3 setting controls the client's drawable pool. WindowServer keeps its own scheduling policy.
* The main series uses 240 requests after 30 warmup frames. `presentedTime` is the drawable's presentation time. Zero or missing timestamps, completion errors and lost visibility remain explicit. A gap spanning a missing timestamp is counted once. Time to acquire a drawable includes backpressure. It does not isolate GPU execution.
* `over_16_67` counts intervals strictly longer than 16.67 ms. `exact_16_67` counts equal intervals separately using the nine logged decimal places. `long_gaps` uses more than 1.5 nominal periods and `three_plus` uses more than 2.5. Percentiles use nearest rank. The average rate uses the number of intervals divided by their total duration. The tool does not certify stable 60 FPS just because a log is complete.
* `pipe.hz` measures the hardware frame counter. `client.desktop` is available only with the ACI timing service and brackets the first and last measured submissions. The optional `worker` and `mapping` deltas bracket the entire process. All three driver measurements include other desktop activity. The per-drawable series is specific to this client.

## Isolated driver controls

See the [test guide](../tests/README.md#internal-panel-recovery). A boot with a matched, separately qualified driver pair is required for candidate results. Keep the same software and load in both arms. Observe `-xegfx_present_trace` on its own first. Test `-xegfx_vsync_tune` and `-xegfx_lazy_map` separately, keeping observation enabled in both arms. Check that `wait60` or `xeaccel_panel_nomap` increases on the intended path. Keep a declined, failed or interrupted path as a separate result.

Only after an independently authorized display power cycle, run the following in the same shell.

```sh
python3 -IB tools/panel60/snapshot.py > "$lab/after.json"
python3 -IB tools/panel60/snapshot.py --compare "$lab/before.json" "$lab/after.json"
```

This comparison expects an unchanged boot, a later sample, a complete display power down/up pair and a reference 6 bpc spatial profile. It cannot verify full-system sleep. A separate optical check is needed for gradients, contrast and physical panel flicker.
