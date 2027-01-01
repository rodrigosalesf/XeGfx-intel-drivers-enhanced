# XeGfx regression runner

## CI and evidence

Run `bash tools/ci.sh "$TMPDIR/xe-check-unique"` in a clean checkout.
Choose a new directory outside the repository. The host gate follows
[WhateverXe's CI approach](https://github.com/rodrigosalesf/WhateverXe-Enhanced/blob/d0065a4eeb30aa97c4c4746b271c9255458bb317/.github/workflows/ci.yml).
It runs deterministic CPU cases, sanitizers, the display simulator with
injected failures, and fixture checks without a running XeGfx installation.

- `--verify DIR` checks file integrity alone. A failed experiment is still
  a valid record. The digest list is local, with no attestation of origin.
- `--verify DIR --require NAME` also checks the named job against the
  current contract. Repeat the option or use a quoted glob. Missing,
  skipped, ignored, failed or timed-out required work fails the gate.
  The job stages must match the stage log. The suite must have no
  failures, required skips or changed inputs. Optional skips remain visible.
- Add `--same-revision` to require the same Git commit and clean source
  trees at test and verification time. Historical reports from other
  revisions remain available with the integrity-only form.

## Internal panel recovery

[Internal display laboratory](../panel60/README.md) documents snapshots,
hardware counter checks and a visible client on a qualified 46a3.
The `panel_exit` CPU job covers fullscreen detection, cancellation and
the transient title bar. `panel_exit_logs` rejects broken evidence and
mismatched timing. With the macOS 26 SDK, `build_panel_repaint` and
`build_panel_exit_checks` compile the optional user app and two manual
fixtures. These jobs never open a window, read screen contents, install
software or edit login items. See [the manual checks](../panel60/repaint/README.md).

The jobs `panel_tools` and `build_panel_client` exercise the analyzers and
compile the client. They never launch a window or read physical registers.

Run `--only visual_reference --require visual_reference --require panel_depth
--require visual_roundtrip --require xifb_sim --require build_intelfb` with a
kernel SDK. The simulator changes the hardware model behind the real
framebuffer. It checks repeated mode selection, a delayed MSA, three
exhausted retries and the negative dither control. Physical resume and a
camera comparison on the panel are separate tests.

The 46a3 Acer's asynchronous BGRA 1920×1080 scanout can try
`-xegfx_lazy_map` separately. It defers the CPU view of the source until
a fallback copy is required. The accelerator keeps its GGTT mapping.
Track `debug.xeaccel_panel_nomap`, `debug.xeaccel_panel_latemap` and
`debug.xeaccel_panel_mapfailed`. These describe direct attempts and
fallback mapping outcomes, not the GPU's upstream rendering traffic.
`xifb_sim` includes a worker case with real swap, mapping decision,
fallback and completion functions. The OS, descriptor, mapping primitive,
copy primitive, GPU and panel remain models.

The CPU job `panel_timing` tests the thresholds and phase counters of
`-xegfx_present_trace`. This independent observation flag enables
`debug.xeaccel_panel60` on the target board. Subtract two snapshots.
For intervals over 25 ms the counters locate the first boundary beyond
one nominal refresh. `handoff` is already late at dispatch, `prepare` is
first late before the arm and `latch` is late by confirmation. These are
timing boundaries, not root causes. Long idle intervals are included.
Copies, missing observations and invalid times break the series.

The paired `-xegfx_vsync_tune` experiment requires the reference
46a3 board, its qualified eDP panel, a native 1080p60 linear primary,
an available display IRQ and default panel power settings. Older peers
and unsupported modes keep the scanline wait. `debug.xefb_visual` adds a
`wait60` line on the matching pair. The values count live-at-entry, IRQ,
late confirmations, cancellations, timeouts and declined waits. They are
worker counters, not frame intervals. A timer or an IRQ alone never proves
that the plane switched. An IOSurface in a GGTT data range lacks the DPT
required for non-linear display 13 scanout. Neither the 7680-byte row
pitch nor the aligned address certifies a Tile-Y layout.

Require `panel_pacing`, `xifb_vblank`, `xe_flippause`, `xifb_sim`,
`build_intelfb` and `build_accel` for changes to this path. Simulated
lost IRQs, power holds, a stalled plane and invalid pitches are covered.
The simulator measures requested virtual waits, excluding OS preemption,
IRQ delivery latency, and the cost of service calls and register reads.

## Installed browsers and the main display

Run these clients as the logged-in user with XeGfx at stage 7. Both
browser clients use the installed graphics stack. They do not load a
candidate passed via `--provider`. Keep the display active throughout
the measurement.

```sh
out=$(mktemp -d)/web
python3 -IB tools/test.py --only web_evidence --gpu \
  --chrome '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome' \
  --require web_evidence --require gpu_webkit --require gpu_display \
  --require gpu_chrome --output "$out"
python3 -IB tools/test.py --verify "$out" --same-revision \
  --require web_evidence --require gpu_webkit --require gpu_display \
  --require gpu_chrome
```

The second command expects a clean checkout at the tested revision.
Only the CPU controls in `web_evidence` run in the host gate. The GPU
jobs read the local [scene](gpu/probe.html). No personal browsing data,
live web page or capture of the desktop is needed.

* `gpu_webkit` uses a nonpersistent WKWebView. A generic Apple GPU
  string alone cannot identify the renderer or prove Safari compatibility.
* `gpu_chrome` verifies the Chrome bundle and nested code, requires an
  explicit browser path and runs a headless instance with a disposable
  profile. It follows [Chromium's macOS test launcher](https://chromium.googlesource.com/chromium/src/+/refs/heads/main/chrome/test/base/test_launcher_utils.cc#72)
  by using an in-memory test keychain. The process keeps its normal home
  directory and never reuses an existing browser profile. Do not reset the
  macOS keychain for this test. It requires an Intel Metal renderer.
  A nonzero exit, watchdog, GPU process crash or graphics error fails the
  job even if the DOM already contains valid pixels. The same headless
  invocation must also write the last composited frame of the local
  page. An independent [Core Graphics checker](gpu/web_surface.c)
  compares all 9,216 pixels against the expected pattern and verifies
  its own rejection of two deliberately altered channels. The evidence
  contains only the synthetic page image in `surface.png`.
* Each browser checks all four channels of 128 by 72 pixels over 64
  frames in WebGL 2 and the vertically flipped Canvas 2D copy. Two
  deliberate corruptions must be detected. Timing includes synchronous
  readback. These numbers do not measure the visible frame rate.
* `gpu_display` records 240 successive Core Video intervals on the main
  display independently of the browsers. Check the callback, predicted
  output and video clock separately. The headless browser can report
  CVDisplayLink errors which are retained in `client.json`. Only code
  `-6670` from headless Chrome is allowed. A successful panel
  measurement does not resolve a headless display warning.

## Sparse textures on the selected provider

Run `sparse_tiles` for host arithmetic and `--require gpu_sparse`
with the same explicit GPU, provider and translator inputs as `gpu_air`.
The client first checks default refusal, then sets `NVMTL_SPARSE_TEXTURES=1`
only in a private process. It requires a sparse queue, single-aspect
RGBA8 images with standard 64 KiB blocks and a compatible memory type.
It compares interior and clipped-edge transfers including row padding,
repeated mapping and heap accounting. The array test checks two layers
independently, including a 512 by 512 image with ten mips. It never
reads unbound pixels. Mapping the first packed mip maps the tail of
that slice on demand. Resources which cannot isolate layer residency
are refused. This does not qualify sparse buffers or Metal 4 queues.

For both direct and indirect lists, regions in the same mode may share a
[queue bind](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueueBindSparse.html).
The plugin deduplicates overlapping blocks in a batch and keeps the drain
before unmapping. Private indirect lists use bounded GPU readback after
prior writers finish. A truncated list has no effect. After a bad region
or insufficient pages, completed earlier regions remain mapped.

Run `--require gpu_stream` with the same inputs to time a moving 1024 by
1024 viewport over a 2048 by 1024 sparse atlas on 128 by 128 RGBA8 tiles.
Each shift evicts eight tiles and admits eight. The measured interval
covers resource updates, one 512 KiB upload, Metal compute and both GPU
completions. Input painting and the comparison of every output pixel
run outside it. The process CPU clock includes all threads. The client
checks 12 warmups and reports 96 frames. `stream_evidence` exercises the
parser. Compare the same workload and translator in alternating processes.
The 60 Hz threshold counts elapsed intervals over 1/60 s. This offscreen
test does not measure display delivery or WindowServer frame rate.

The [Metal tail rules](https://developer.apple.com/documentation/metal/assigning-memory-to-sparse-textures)
and [Vulkan sparse requirements](https://docs.vulkan.org/refpages/latest/refpages/source/VkSparseImageMemoryRequirements.html)
guide the translation. For the ANV layout see the MIT-licensed reference
Mesa 26.3.0-devel, `src/intel/vulkan/anv_sparse.c`, revision
`bffd91947efc1932da99aca69fc540d6d4201b0c`. The driver queries the running
implementation for the image offsets and stride.

The resource-state encoder records a submission boundary. It captures
direct regions by value and retains shared indirect lists through the
preceding GPU work. The test drops an unsubmitted mapping, holds one
behind an unsignalled event, fills a shared list with a GPU blit, and
checks that a mapping exceeding the heap budget leaves the region
unchanged. A failed individual region stops the remaining operations.
Earlier completed regions are not rolled back. Private indirect lists
and Metal 4 mapping commands are outside this path.

The [Metal mapping contract](https://developer.apple.com/documentation/metal/mtlresourcestatecommandencoder/updatetexturemapping%28_%3Amode%3Aregion%3Amiplevel%3Aslice%3A%29)
uses tile coordinates. Region conversion follows MTLDevice.h in the macOS
26.5 SDK. Vulkan block dimensions and tail limits come from the driver.

## Display and task queues

Use `--only display_ids --require display_ids --require xifb_tiles
--require panel_depth --require visual_reference --require colour_writer
--require xifb_sim` for the display policy. The ID test compares the
framebuffer's integrated display 12/13 allowlist with the i915-derived
inventory in `kexts/NMIntelFB/display_ids.inc` across all 16-bit device
IDs. DG1 is outside both paths. A78B belongs to display 12 even though
A7A0 and A7A1 use 13. 7D67 uses its independent display 14 path.
Panel depth remains readable on an unknown ID. A model-specific profile
requires the selected rule in `xifb_board.h` and the checks at the call
site. Panel identity cannot enable experimental DDC. The port also
requires an exact subsystem match, opt-in and trusted firmware wiring.
An inventory match or a simulation does not demonstrate a real display.

The jobs `taskq_thread` and `taskq_address` extract the shim's taskqueue
worker, admission, cancellation and drain functions. A live pthread holds
one callback while another waits on a pending task. Check cancellation
before the pending flag, wakeups without unrelated retirements, priority,
FIFO for ties, and reuse after callback completion. Semantics follow
FreeBSD d2145e9b96448da34d3cfede24c509af6d830c92 (BSD-2-Clause),
`sys/kern/subr_taskqueue.c` and `sys/compat/linuxkpi/common/include/linux/kthread.h`.
This does not test the XNU scheduler or qualify system sleep.

The host jobs `xg_pm_down`, `xg_pm_gates` and `xg_pm_up` exercise suspension,
concurrent admission and wake. The wake test extracts the driver functions
and injects clock delays, a missing PCI response and partial engine failures
on two model GTs. It never suspends a Mac. The 4.5 s deadline bounds new
register probes. It cannot bound the scheduler delay of a sleeping worker.

The `xg_idle` sanitized host test exercises ten cases of the optional
`debug.xegfx_idle` reader. On the new core at stage 7, this read-only
sysctl obtains the primary GT only when already awake. A parked sample
contains just `gt 0 awake 0`. A closed gate, lost device or wedge returns
an error. Do not treat any of those states as zero or full RC6 residency.
Difference two valid readings of `rc6_ns` and `now_ns` over a short stable
interval within one boot. Reject a reset, suspend or invalid counter.
A register read can perturb the interval. GuC readiness, SLPC selection
and HuC status describe separate properties. HuC 1 is fully authenticated,
2 is clear media only, 0 is unauthenticated and a negative value is an
error. A state sample is neither a power reading nor a full sleep test.

Reference for the awake-only access, counter and HuC status semantics
is FreeBSD drm-kmod (MIT i915 files, c16de0f9fa84f70b9551f69fde837a7f3a73c0e9),
`i915_pmu.c`, `gt/intel_rc6.c` and `gt/uc/intel_huc.c`.

From the repository root on an Intel Mac with Python 3.9+ and the Apple command
line tools, start with a short selection. Pick a new path for every run.

```sh
python3 -IB tools/test.py --list
out="$(mktemp -d)/checks"
python3 -IB tools/test.py --only panel_depth --require shader_modes \
    --require runner_contract --output "$out"
python3 -IB tools/test.py --verify "$out"
```

`--list` prints JSON without starting tests. `--only` selects shell globs and
`--require` adds mandatory jobs. Quote patterns. With no `--only` the entire
inventory is selected. A typo that matches nothing is an error. Jobs run with
a deadline covering all stages (default 900 seconds). `--jobs` bounds parallel
host jobs, default 3. Cargo and GPU jobs run individually after host work.

### Inputs and side effects

| Mode | What runs |
| --- | --- |
| Default | Host checks, simulation with planted faults, sanitizer tests, shim source extraction and fixture digests. Missing optional inputs appear as skips. |
| `--fixtures` | Installer, mux and G15 script tests using temporary fixtures. Does not run the live installer. `gc6_guard` remains excluded under the active-display rule in `g15/provas.py`. |
| `--xnu-ref DIR` | Source tree with `osfmk/kern/kern_types.h` for shim constants. |
| `--cargo` | Locked offline translator and wrapper tests. Prepare the Cargo cache and put the Khronos `spirv-val` on PATH. Ignored cases have their own count. |
| `--deps DIR` or `--vk-include DIR` | Vulkan headers from `DIR/Vulkan-Headers/include` or an explicit include directory for video host tests and the GPU probe. |
| `--kext-sdk DIR`, `--ogkm DIR`, `--plugin-sdk DIR`, `--deps DIR`, `--web-deps DIR` | Build IntelFB, AGDC, Accel, the plugin and WebKit when their inputs are present. Supply a kernel SDK, open GPU kernel module sources, a Metal 4 SDK, plugin dependencies and WebKit dependency root, respectively. Each build writes to its own directory. The core kext and active kernel collection are outside this runner. |
| `--llvm FILE` | Test an original unmodified LLVM library with its sibling zstd. The tool works on copies. |
| `--chrome FILE` | Optional signed Google Chrome executable for the local-only `gpu_chrome` case. Requires `--gpu`. |
| `--gpu` | Explicitly opt into local XeGfx GPU tests as the logged-in user. The plugin clients require stage 7 and use `--provider FILE` (standalone driver executable) and `--translator FILE` (signed dylib). Standalone builds are staged privately. The installed pair can be checked in place. The installed Mesa, runtime helpers and kexts are still in use. |
| `--gpu --video-bin DIR` | Local VideoToolbox dylib and signed clients built by `video/build.sh`. The media matrix also needs ffmpeg with x265, libvpx and libaom. `--long-hdr` adds the long 4K test with a repeated sequence. |

Run the affected checks as required jobs. For example, after a plugin change
use the executable from the candidate build explicitly. No build result is
selected as the GPU provider automatically.

```sh
python3 -IB tools/test.py --gpu --provider "$driver" --translator "$translator" \
    --only translator_abi --require gpu_archive --require gpu_vfe --require gpu_events --require gpu_surface
python3 -IB tools/test.py --cargo --only 'rust_*' --require 'rust_*'
```

#### Recheck a deployed pair

For a post-boot test, provide the **executable** of the installed bundle and
its matching translator. The runner verifies the signed bundle in place. It
never writes into the bundle or copies just its executable out of the signature.
Standalone builds still stage the requested translator in the private run
directory. An installed plugin paired with a different translator is rejected.
The consumer must log exactly one matching translator path and UUID. Both
files must retain their input hashes throughout the test.

```sh
gpu=/Library/GPUBundles
out="$(mktemp -d)/after-boot"
python3 -IB tools/test.py --gpu --output "$out" \
  --provider "$gpu/NVMTLDriverXe.bundle/Contents/MacOS/NVMTLDriverXe" \
  --translator "$gpu/nvmtl-xe/libnvmtl_translate.dylib" --video-bin "$gpu/nvmtl-xe" \
  --only gpu_surface --require gpu_surface --require gpu_events --require gpu_video_metal
python3 -IB tools/test.py --verify "$out"
```

Clients run offscreen with private caches. Their image identities say nothing
about which plugin another process such as WindowServer has loaded. Use a
separate directory containing the signed diagnostic clients for `gpu_video`.

Run `--require gpu_archive_abi` on the version 3 provider to test an archive
across isolated caches in four processes. A positive consumer checks Vulkan
cache hits and compute and render output. Other readers change AIR unrolling
or alignment guards independently and must refuse the file before any Vulkan
import. Foreign driver, GPU, UUID, binding ABI, translator and lowering
fixtures carry recomputed checksums. Version 2 files lack this identity.
Recreate the archive from its source descriptors and write it atomically.
The `gpu_archive` round trip remains available for older providers.

Add `--require gpu_archive_cross --peer-translator /path/to/other.dylib`
with a standalone `--provider` and the usual `--translator`. The two signed
images must have distinct UUIDs and digests. In both directions, a fresh
process reopens the archive with its matching translator, executes the
compute and render pipelines and checks the native application cache hits.
A third process with the other translator must reject that unmodified
archive before consuming modules or importing Vulkan data. The driver
bytes stay identical for all six processes. No installed file is replaced.

`--require gpu_tile` covers the opt-in `NVMTL_TILE_SHADING=1` path and
the default refusal. It builds a tile pipeline synchronously and via its
completion handler. An implicit imageblock must see a red clear, a
later load and two dispatches in one pass. Check RGBA8 and BGRA8 pixels
with and without public shader write usage, 16 and 32 wide RGBA tiles,
and two queues sharing a private BGRA texture. The consumer commit must
return before the producer signals. Check rejection of texture views,
mip levels, sample and format mismatches and IOSurface attachments.
This path uses compute between render segments, without native tile memory.
The interface is specified in Apple's [Metal Shading Language
Specification](https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf).

Run `--require gpu_tileflow` for 96 measured private BGRA8 frames at
1280 by 720 after 8 warmups. The shader changes all three color channels.
The client checks all four channels of every pixel after each frame.
Warmups also report provider allocation bytes before and after recording,
while the encoder still owns any conversion image. This is neither process
RSS nor bandwidth. The tile correctness job tests two color attachments
in all four combinations of RGBA and BGRA, including alpha.
Times include encoding, submission and completion of one pass. Readback
and CPU validation are separate. Compare paired runs with the same
translator and environment. This is offscreen work with no display pacing.

For the cold asynchronous mesh pipeline cost, run `--require gpu_meshclock`.
This separate client mode only creates and submits a direct mesh pipeline.
Each process starts with new cache directories. The client times the call
and the arrival of its callback, then checks all 2,048 output pixels and a
nested error callback. Compare the same translator and workload on both
providers. No object commands or screen presentation are used in this job.

Run `--require gpu_meshguard` on Intel with a release provider. It checks
synchronous and asynchronous rejection of an object pipeline, then draws
a direct mesh and checks its pixels. It never submits object work. The
bounded prototype retained the clear color instead of the triangle on
46A3. Keep positive `gpu_mesh` testing separate. Its bounded path is only
available to a non-release build compiled with `NVMTL_BOUNDED_OBJECT_LAB`.
Release providers reject the Intel object stage regardless of that define.

Run `--require mesh_grid` on the host to exercise object and mesh limits
under ASan and UBSan. `--require gpu_mesh` runs one signed Metal client
with a single compiler worker. It needs a provider and translator with
bounded object support (lowering mode 3). The client checks that the
pipeline actually selected that path before submitting any object draw.
An older provider can compile a pipeline but cannot pass that check.
The previous GPU-generated object dispatch and indirect draw lost the
Vulkan device in an isolated Intel test. Do not use them as a benchmark.

The job tests a direct mesh, passing data from an object stage, reusing
buffer index 0 independently in the two stages, and a zero-size mesh
grid. It checks the full BGRA output and a separate counter updated by the
mesh function. Inactive groups must have no side effects. The asynchronous
handler must survive immediate descriptor reuse and a nested request.
These are compute and vertex stages. This test cannot demonstrate native
Vulkan mesh or task shaders. The [Metal specification](https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf)
defines the interface. See also the syntax examples in
[metal2vulkan](https://github.com/steelbrain/metal2vulkan/tree/ca0787012b3afa603bcf5f75b08907e6dd84abf9/crates/metal2vulkan-validation/fixtures/public)
under LGPL-3.0-or-later or GPL-2.0-or-later. The client uses its own
shader, inputs and reference values.

Run `--require gpu_async` to test asynchronous library creation and function
specialization by name and descriptor. The client immediately reuses the
source, options, names, constants and descriptor, runs all 12 resulting
kernels and checks error callbacks. A callback waits for another compilation
with the compiler queue limited to one worker, then the suite repeats using
the default width. See Apple's [function specialization guide](https://developer.apple.com/documentation/metal/using-function-specialization-to-build-pipeline-variants).

`--require gpu_cadence` uses the main display's Core Video ticks to pace an
offscreen 512 by 512 animation with the default provider settings. After
12 warmups, one in six of 96 frames requests a new Metal source library.
All 16 compiled programs are also executed and checked after the sequence.
Frames are timed from the callback to GPU completion, including the wakeup
delay, excluding pixel verification. The separate request time measures
how long the calling thread spends inside the API. The completion time
includes queueing. Tick gaps count callbacks skipped between submissions,
including any time spent checking pixels. The client neither presents a
drawable nor counts dropped display frames. No speed threshold gates CI.

Add `--require gpu_air` to verify integer texture and buffer atomics, SIMD
and quad operations, and five sets of function constants on the selected
provider. Repeat the scalar, vector and optional boolean cases with
`NVMTL_FC_SPEC=1` and in a fresh process given only the two unspecialized
modules on disk. Fail on fallback, a rebuild or incorrect values. The client
checks per-lane values and unordered atomic tickets on the GPU. The runner checks each shader cache footer, validates the
compute modules with `spirv-val --target-env vulkan1.3`, and checks the
operations with `spirv-dis`. Both utilities must be on PATH.

Use `--gpu --translator FILE --deps DIR --only gpu_callback --require gpu_callback`
for the read-only AIR callback cursor. The job rejects a mutable table,
validates the translated module and executes the read-only case through the
XeGfx Vulkan ICD. It needs Vulkan 1.3, shaderInt64 and bufferDeviceAddress.
Each dispatch uses one invocation and different table and destination offsets
in a private 4 KiB allocation. All bytes including the decoys are checked.
This exercises the translator and ANV with the address-table ABI, independently
of the Metal plugin.

Add `--require gpu_icb` with the provider and translator to run the
experimental GPU-authored indirect commands. A separate process verifies
CPU replay. The GPU runs leave all CPU slots unarmed. A compute kernel writes the pipeline, per-slot addresses,
dispatch or draw, and a nonzero-offset range. Compare every value and
pixel for full and GPU-selected ranges. The render path mixes direct
triangles and 16/32-bit indexed triangles. Repeat with dynamic uniform
and storage address tables. Check partial host reset,
ordered GPU copy and reset after a writer, overlapping moves in both
directions and an empty source after reset. Validate SPIR-V before and after lowering
and require the five shader stages to use the intended table.

This opts in only the isolated test processes. Replay uses the existing
Vulkan compute gather and indirect calls. It covers 32×1×1 compute groups
and four slots. It does not qualify arbitrary threadgroup sizes, sparse
resources or a hardware device-generated-commands extension.

The `gpu_events` client checks a Metal 3 GPU → CPU → GPU exchange and a Metal 4
consumer submitted before its producer on another queue. It repeats with
submit-ahead and event folding disabled. It compares data, checks the event
listener and issues a CPU rescue signal only after a failed bounded wait.
It also holds 72 unsubmitted recordings across a queue change. This exercises
in-process Metal scheduling on a single Vulkan queue. Neither cross-process
handles nor direct kernel syncobj export is covered. See Apple's
[shared events](https://developer.apple.com/documentation/metal/synchronizing-events-between-a-gpu-and-the-cpu)
and [Metal 4 command model](https://developer.apple.com/documentation/metal/understanding-the-metal-4-core-api).

Use `--require gpu_residency` with the same provider inputs for staged
membership, heap lifetime and queue removal during an event wait. It exercises
normal, validation-only and selective ANV lists. The last two runs require the
list counters from [this Mesa patch](../../package/patches/mesa-submit-list.patch).
Unlisted references and unlisted bindings must both stay at zero for the
buffer path. Heap submissions preserve the conservative full list. The checks
follow the macOS 26 SDK `MTLResidencySet.h` contract for pending membership
and committed bytes. They cover lifetime in the plugin and the i915 submit
list, without claiming VM_BIND or eviction under physical pressure.

`xe_residency` exercises the same set implementation with concurrent host
allocations under ASan/UBSan and TSan. `xe_use_list` tests both allocation
failures at each of four growth points, including the room reserved for
coverage and the 192 optional binding checks.

The `gpu_surface` client delays a Metal producer using a shared event.
It commits from a separate thread to allow providers with synchronous
submission. It alternates two queues on a padded BGRA IOSurface and checks
every active pixel and padding byte after each completion. Run it serially
on a stable system with the selected plugin. It does not replace the plugin
in WindowServer or qualify a kernel wait path.

The same client tests the 24-entry host image cache with its XeGfx default
and with NVMTL_HOST_KEEP=0. It reopens a live surface through a Mach port,
checks that a recent import survives eviction ahead of a cold one, and
observes its later release with weak references. This measures reuse and
the bound on the cache. Frame rate and energy require separate measurements.

The plugin retains at most 24 host imports and 256 MiB. A zero-size or
oversize surface can still be used by its caller without entering this keep.
A dispatch memory warning limits new admissions and renewals to six entries
and 64 MiB total. Critical pressure pauses both. An alert only changes the
policy. Existing references age out on the normal timer or fall out on a
later wrap, without invalidating a caller's live resource. Normal pressure
restores the full budget. The dispatch source is shared for the life of this
process. If unavailable, the count, byte and time limits remain in effect.

`host_keep_address` and `host_keep_thread` use the production keep under
sanitizers with a simulated clock, synthetic byte charges and dispatch events.
They verify bounds, expiry, callback failure and concurrent use without
inducing pressure in other applications. The tests follow the memory pressure
guidance in the macOS SDK's `dispatch/source.h`.

### Core Image handoff

`gpu_coreimage` runs a GPU writer and a Core Image consumer in separate
processes. The writer uses `--provider` and `--translator`. The consumer
requires the signed system XeGfx pair and obtains its device through
`MTLCreateSystemDefaultDevice`. This split matters because creating a
CIContext may also load the installed Metal plugin, duplicating Objective-C
classes if the process already opened a different version explicitly.

A private Mach channel carries two retained BGRA surfaces. After a compute
write completes, Core Image swaps red and blue in sRGB and signals completion
before the producer samples the returned texture on the GPU. The CPU then
checks both views, an independent expected value and the row padding. The
last frame includes a deliberate one-component change. Logs must establish
the exact providers, translators and surface paths. The test covers host and
private images on the producer, with a host import on the system side.
This offscreen round trip uses explicit completion boundaries. It does not
establish WindowServer composition, refresh rate or the installed behavior
of a staged plugin.

### Video memory budget

The `video_planes` host cases simulate reuse, import failure, fallback
and count and byte limits with the real importer under sanitizers.
Run `--gpu --video-bin "$dir" --only gpu_player --require gpu_player`
to check out-of-order seeks with the signed libnmxvt, FFmpeg (libx264
and libx265) and ffprobe. The silent AVPlayer client requests sixteen
pictures in each of three local 640x360 movies. It crosses key pictures
and B pictures, checks exact presentation time, two IOSurface planes,
and BT.2020/PQ for Main10. Software decode supplies independent hashes
of the visible samples. The client reads pixels on the CPU only to
check them. This does not test a physical HDR display or continuous
playback. Run `player_evidence` without a GPU to exercise refusal cases.

`gpu_video` also retains twelve distinct 4K Main10 output frames, verifies
their HDR tags and direct copy count, and compares allocations with the
live import list at invalidation. This case needs about 285 MiB for the
pictures in addition to the decoder and encoder working sets. Rebuild
both the library and the movie client with `video/build.sh`. The cache
limit is per decoder. The reported allocation sizes do not measure total
wired memory or process footprint. The client retains all twelve pictures
until it finishes decoding, regardless of decoder cache eviction.

The media matrix also exercises seek preroll with
`kVTDecodeFrame_DoNotOutputFrame` on H.264, HEVC, VP9 and AV1. Each client
requests five hidden pictures, one hidden picture with an additional hint
and a gap of three around a GOP boundary in the IVF fixtures. All nine must
complete without an image or a drop. The remaining pixels must match an
independently trimmed reference. The direct branch checks the exact number
of transfers. The decoder must still consume every sample to preserve the
reference pictures needed for inter prediction. This case checks preroll
and resumption within a session, not a player's random-access behavior.

The two synthetic HDR checks have no B frames and start at timestamp zero.
The movie client checks every output timestamp against the exact 30 Hz clock.
`gpu_video` compares all twelve visible P010 pictures to FFmpeg.
`gpu_video_hdr` (`--long-hdr`) uses 100 repetitions of 90 encoded frames and
checks picture 1, every 97th picture thereafter and the last. These 94 samples
cover all 90 source positions. In this mode only those samples are mapped for
CPU validation. The test requires 32 ordered, nonzero footprint measurements
and one after invalidation. It reports the readings without asserting a fixed
memory limit across systems. `video_hdr` exercises the evidence checks without
a GPU, including missing and corrupt samples. Neither test measures display
output or the cost of playback with all readbacks disabled.

The GPU job `gpu_video_import` uses `--gpu --deps DIR` or `--gpu --vk-include DIR`.
It links the production XeHost importer into a test client and loads the
installed Intel Vulkan driver. It checks twelve distinct Mach wrappers of one
two-plane CoreVideo allocation per format (420v and x420), with a single
retained Vulkan buffer per mapping. A transfer on the GPU writes new data on
both planes before each readback through the original surface. Padding rows
must remain intact. These fixtures require the same mapped addresses and
distinct wrapper references. They measure cache entries and charges, not
physical RAM saved. This job does not select a VideoToolbox dylib.

A second pool exercises 51 real GPU transfers per format while injecting
only the observed pressure level. The decoder samples the macOS pressure
sysctl at most once per second of active imports. It keeps the latest
successful observation across unavailable readings. Warning reduces retention
to six surfaces and 64 MiB, except for a single larger active frame. Critical
keeps just the current output. Normal restores the 24-surface, 256 MiB limits.
The decoder trims only between completed transfers, including on cache hits.
An inactive decoder does not immediately shed its pool. See the macOS
dispatch-level mapping in XNU ac9718fb1af618d5ce8678d0dc6e8a58f252216f
(`bsd/kern/kern_memorystatus_notify.c`, APSL-2.0, reference only).

### VideoToolbox to Metal

Run `--gpu --provider FILE --translator FILE --video-bin DIR --only gpu_video_metal --require gpu_video_metal`
with FFmpeg including libx264 and libx265. A decoder process passes one
private IOSurface at a time to the selected Metal plugin using Mach rights.
The dedicated renderer acknowledges completion before recycling. Process
separation avoids Objective-C class collisions when VideoToolbox enumerates
the installed GPU. The test needs an empty inherited port slot in the
standalone client. It never registers a global service.

The client uses H.264, HEVC Main and 4K Main10 with BT.2020 and PQ. It reads
both planes in a shader and checks every visible component against a
separate FFmpeg software decode. The CPU reads the comparison buffer.
The direct decoder still performs one GPU copy into the IOSurface.
Forced intermediate transfers and a damaged Y/UV reference act as controls.
The fixtures have no B frames. This does not measure throughput, HDR panel
output, WindowServer, display scanout or player behavior.

### WindowServer surface ordering

`--only xe_surface --require xe_surface` tests producer admission, repeated
timeouts, client teardown and overlapping publications. It extracts the kernel
wait loop and plugin paths with simulated locks, clock, connection, surfaces
and completion. The CPU case also reuses the surface ID after cancellation
and checks for partial writes, stale callbacks and unwanted copies. Only a
valid publication earns the completion boost. A separate transport test injects truncated replies and checks
that selector 8 never falls back to selector 1 after a refused mark.

The opt-in boot argument `xegfxsurfsync=1` enables selector 8 on the Intel
accelerator. Both ends must support it. The default accelerator retains the
older interface. On a strict accelerator, the legacy probe refuses the handoff
so older plugins keep their own wait. An accepted mark belongs to one user
client until its last producer publishes. Changing the global switch stops
new admissions without discarding owned marks. A timeout skips that frame.
On disconnect the kernel clears that client's entries and cancels sleepers.
The counters `debug.xeaccel_surface_gpu_{strict,refused,canceled,timeouts}`
distinguish the mode, refusals, disconnects and missed deadlines.

If a command cannot delegate all its writes, the plugin checks actual
execution on the local condition variable. The synchronous presentation
entry point returns failure if its one-second deadline expires. A regular
asynchronous commit retains its bounded readback wait. These paths use
existing GPU completion notifications. No native fence descriptor crosses
the process boundary. Offscreen pixel tests cannot qualify a live system
compositor or a mixed driver installation.

### Power and memory pressure

Run `--fixtures --only xe_boost --require xe_boost --require xe_boost_timer --require medir_conta`.
The timer test compiles the real boost worker with a simulated clock,
thread call, lock and GT bridge. It covers expiration, concurrent arrivals
during restoration and refused operations. The meter fixture substitutes
`ioreg` and `pkgc`. Package energy must be present. Optional missing
counters stay blank, as does battery discharge when the battery has
no new reading in the interval. A slow battery may supply too few
readings for a verdict. The fixture performs no live power adjustments.

Run `--only xg_ggtt --require xg_ggtt --require 'xg_pm_*' --require xg_pressure --require xg_loose` to exercise
the two suspend gates, refusal and rollback, monitor transitions, reclaim
admission and cached page release. The [pressure guide](../../docs/xg_pressure.md)
details the host substitutions and the limits of those tests. These jobs
leave the laptop awake and do not induce memory pressure. The pressure
fixture exercises a gate reopening on the first or final recheck, persistent
refusal, downgrade, cancellation, interrupted waits and terminal errors.
A resample must occur without holding the PCI device or submission gate.
One persistent pressure level must never cause two successful GEM batches.

`xg_ggtt` injects loss between the original three probes, changes in snapshot
size, invalid page ranges and allocation failures. The MMIO array records every
address read or written. The experimental boot option `xegfxggttfull=1` reads
every saved GGTT entry on wake and writes only mismatches. This covers only
reserved GGTT ranges. It skips holes and does not inspect PPGTT mappings.
Without the option the driver samples the first, middle and last entries of
each range as before. In `debug.xegfx_pm_info`, `checked` counts entries in the
full comparison, `rewritten` counts stored PTEs in either mode. On a separately
authorized boot, compare `up` time, reset counts, repeated wake results and
frame integrity. MMIO latency cannot be derived from this host test.

### Reading results

The runner prints a summary and output location. Inspect `results.json`, the
per-job `test.log` and any nested records before claiming coverage. The summary
distinguishes failures, skips, unselected jobs, ignored cases and changes to
the revision or supplied binaries. A failed stage, a required skip or input
drift returns 1. Bad CLI input returns 2. A successful partial run can have
`fully_executed=false`. The excluded job prevents full inventory qualification.

`--verify` checks the current file set and SHA-256 digests against the local
manifest, including logs and the summary. It omits symbolic links to avoid
traversing runtime helpers. This checks integrity against that manifest only.
It cannot attest to execution or protect against replacing both files and
manifest. Keep the directory private. Logs and build files can contain paths
and machine data.

### Adding a contract

Use `tools/xe_test_jobs.py` to register the input requirements, build and
execution stages. Classify new `tools/tests/test_*.sh` scripts explicitly.
`shim/tests/t_*.c` and `.cpp` files use the extraction harness automatically.
Check omissions, a negative control and the full path to an observable result.
For a visual fix, compare the independent reference against all pixels and
verify the loaded images. Document what the test cannot prove.

The interface follows [WhateverXe-Enhanced's runner](https://github.com/rodrigosalesf/WhateverXe-Enhanced/blob/d0065a4eeb30aa97c4c4746b271c9255458bb317/tools/test.py)
and [contract maintenance rules](https://github.com/rodrigosalesf/WhateverXe-Enhanced/blob/d0065a4eeb30aa97c4c4746b271c9255458bb317/tests/README.md).
The registry, process supervisor and job checks here are specific to XeGfx.

### Display 13 scaling

Run `xifb_sim` and the `xifb_*` host contracts together with `k5_scaled`.
The 46A3 fixture uses a 1920 × 1080 panel with totals of 2250 × 1132.
The 2560 × 1440 and 2880 × 1620 modes describe desktop buffers.
The panel timing stays fixed. The tests also reject oversized modes and
detect missing SAGV updates, clock drift and missing cursor restoration.
These checks exercise a model. Physical scaling still needs a separate boot.

### Output identity and VBlank

`k5_scaled` runs the AGDC loader and vendor methods against a synthetic
IORegistry. It checks independent colour, timing and scaler replies, mixed
implicit and explicit indices, duplicate indices, GPU ownership, retirement
during a query and publication while four readers are active. The missing
index of a single internal framebuffer maps to slot zero. A competing zero
makes that slot ambiguous. K5's slot number, the panel's DDC connection
and the physical display pipe are separate identifiers.

`xifb_vblank` compiles IntelFB's registration and interrupt code with the
`xg_vblank.c` bridge and simulated registers. It checks the pending interrupt,
mask transitions, rollback, self-removal, foreign removal and slot reuse.
Both jobs run AddressSanitizer with UndefinedBehaviorSanitizer, then
ThreadSanitizer separately. The simulator also checks EDID block bounds,
a retired panel, the wrong connector, and the source size and link timing
at each Display 13 mode change.

```bash
out="$(mktemp -d)/outputs"
python3 -IB tools/test.py --output "$out" --only 'xifb_*' --require 'xifb_*' \
  --require k5_scaled --require panel_depth --require visual_roundtrip \
  --require colour_coefficients --require colour_writer \
  --require build_intelfb --require build_agdc \
  --kext-sdk "$SDKK" --ogkm "$OGKM" --deps "$XEGFX_DEPS"
python3 -IB tools/test.py --verify "$out"
```

The full simulator matrix currently exercises 130 passing cases and 22
injected faults. To reproduce the forced power-loss scenario in isolation,
use the recovery options below **only as arguments to the simulator**.
Omitting its recovery mask while forcing the same power cut produced 198
faults on both the previous revision and the session 03 code.

```bash
bash tools/tests/test_xifb_sim.sh acer46a3 modes xeintelfbpower=0x38000 \
  xeintelfbhidpi=1 -xegfx-adlp-visual +check13=1 +expect_misc=0x01800150 \
  +expect_maxw=2880 +modesleep=3
```

No physical display or sleep transition is involved. Keep the raw logs local.


### HDMI and audio

The [eleven HDMI programs](../../harness/hdmi/README.md) run as `xifb_hdmi`.
Each program must finish exactly once with its own completion record.
`xifb_hdmi_probe` uses synthetic inputs for privacy and failure checks.
The mirror status must describe the same DDC generation before and after
sampling. Audio ancestry is checked separately from the global codec list.
The `xifb_sim` job covers the transmitter, colour bars, slot reuse, plug
events, register failures, power transitions and cleanup on a model.
`k5_scaled` also exercises the Accel panel slot and colour lookup. The
simulator checks the optional VBT property and the manual DDC path through
the framebuffer's sysctl handlers. It injects foreign boards, clocks,
interrupts, PM transitions, changed blocks, bad segments and ownership loss.
The `adlp` clock and rollback exercise runs on a separate register model.
The live inventory is a separate manual read with `python3 -IB tools/hdmi_probe.py`.
