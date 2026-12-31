# HDMI and audio contracts

Run `bash harness/hdmi/run.sh` for the eleven portable C++17 programs.
For AddressSanitizer, UndefinedBehaviorSanitizer, per-program completion
checks and a verified manifest, use the [runner](../../tools/tests/README.md).

```sh
out="$(mktemp -d)/hdmi"
python3 -IB tools/test.py --output "$out" --only 'xifb_hdmi*' \
  --require xifb_hdmi --require xifb_hdmi_probe --require runner_contract
python3 -IB tools/test.py --verify "$out"
```

The six original programs cover DDC, the isolated clock diagnostic, the
38 legacy modes, PLL and AVI data, ELD, CTA extensions and RGB range.
Sanitized Samsung, LG and Odyssey fixtures retain timings and audio data.
A verified EDID prefix remains useful for diagnostics. Active planning
requires all declared blocks and rejects extension-count overrides.

| Additional program | Coverage |
| --- | --- |
| `hotplug` | Monitor replacement, fresh EDID and ELD per connection, CTA VICs 97 and 95, 1,000 alternating connections, SCDC verification and rollback after failed signal confirmation. |
| `audio` | Stereo LPCM at 48 kHz and 16 bits in one descriptor, N/CTS, packet zero, full and compact layouts, readback and rollback. |
| `route` | Selected HDA converter on the same connector, generation and transcoder. Short and long connection lists, explicit and inherited formats, loss of ownership. |
| `segments` | Combined E-DDC transactions, extensions beyond 256 bytes, short reads, checksum, base recheck and removal during every transfer. |
| `adlp` | Exact 1080p60 on either spare combo PLL, disjoint DBUF and GGTT ranges, clock failures, seven timing words, loss of ownership and rollback. Host model only. |

The model covers fixed native HDMI on DDI B with an identified DDC pin,
8-bit RGB and a verified 38.4 MHz reference. It intersects firmware, source
and sink limits. 3840 × 2160 at 60 Hz needs a 594 MHz budget and SCDC at
both ends. Lower advertised timings can qualify independently. DP, USB-C,
eDP, DVI, LSPCON and ambiguous routes stay outside this path.

The display owner must serialize the connector, provide live HPD, power,
clock and link evidence and revoke ownership at every hotplug and power
transition. Each adapter must enforce ownership and deadlines internally.
The `xifb_sim` job exercises IntelFB's DDC adapter, TMDS transmitter and
mirror through a simulated register bank and memory provider. The simulation
sends no hardware commands. The independent transaction in
`xefb_adlp_stage.h` remains host-only. Real signal, SCDC, HDA, hotplug
qualification and extended-desktop publication are still open.

On macOS, `python3 -IB tools/hdmi_probe.py` reads a filtered inventory.
It emits no display names, EDIDs, serials or IORegistry paths. A failed
source yields `null`, an error category and a nonzero exit. Empty arrays
mean no matching entries were observed. The optional `xeintelfbhdmiinfo=1`
diagnostic only reports a valid route when a Display 13 panel path already
reads its VBT. A route cannot establish a live signal or audible playback.

### Manual Acer diagnostic

The default path performs no external transactions. The experimental
`xeintelfbhdmiprobe=1` boot option exposes two controls only for Display 13
on `8086:46A3` with subsystem `1025:1616`. It is independent of the passive
VBT report. Enabling the option alone never starts a transfer.

In an authorized test boot, a privileged write of integer 1 to
`debug.xefb_hdmi_probe` requests one synchronous diagnostic. This **does
write GMBUS commands**. The driver requires a valid VBT with one fixed DDI B
route on pin 2, stage 7, a claimed GPU, an awake accelerated 1080p panel,
a quiet interrupt path, idle B, and HPD. It refuses experimental power
states, display transitions, busy buses and ambiguous firmware. It checks
all advertised EDID blocks twice, up to eight blocks. The plan requires
CTA VIC 16 or the corresponding RGB timing, a 38.4 MHz reference, an
unused combo PLL and independent DBUF space. In an unjoined A+B layout,
the B primary and cursor use absolute blocks 2048–4095 for ownership and
bank-relative indices 0–2047 for their hardware fields. The plan sizes the
cursor from the available latency levels including SAGV. The command
leaves PLLs, memory reservations, display publication, SCDC and HDA
untouched.

Reading `debug.xefb_hdmi_last` reports the last attempt. It can outlive a
disconnect. Read it as history only. Its ASCII fields are
`v1 sequence state ddc pin blocks sink_kHz flags plan_kHz pll`.
Sequence zero means no request. Only `prepared` carries a proposed clock,
PLL and sink capabilities. Bits 0 through 4 describe advertised RGB
1080p60, RGB 2160p30, RGB 2160p60, SCDC and 48 kHz 16-bit stereo LPCM
respectively. They establish neither a transmitted mode nor a working
audio device. Every new attempt invalidates the previous plan.

### Manual 1080p60 transmitter

The test pair is for one Display 13 board, PCI `8086:46a3`, subsystem
`1025:1616`. IntelFB checks these IDs. It accepts only direct HDMI on DDI B
with a validated VBT pin 2 and a supported electrical level (0 through 6).
Unknown hardware keeps its default behavior. Neither driver starts an output
on its own.

For a controlled lab build, set the boolean `XeGfxHDMILab` in both matching
IOKit personalities (`XeGfxIntelFramebuffer` and `XeGfxAccel`) **before
signing**. The stock plists do not set it. An explicit `xeintelfbhdmimirror`
boot value overrides that property. Only the value 1 enables the path.
The transmitter option also exposes the DDC controls above. The probe-only
option cannot enable the transmitter. Never load a new display provider into
a running desktop. Verify recovery, signatures and both **loaded** image
UUIDs before using any manual controls.

The following steps are separate experiments in a qualified lab boot.
Use the internal display as the control and stop on any regression.

1. Read `debug.xefb_hdmi_status`. A missing control, `firmware`, `route`
   or `level` needs investigation first. A value of `off idle` only means
   the manual path is present.
2. With the monitor connected, request a new privileged
   `debug.xefb_hdmi_probe=1`. Check for an incremented sequence, `prepared`,
   `ok`, pin 2 and 148500 kHz in `debug.xefb_hdmi_last`.
3. Request `debug.xefb_hdmi_mirror=2` for eight colour bars. Check the
   monitor's own frequency report and the internal panel. The timer should
   return to `off expired` after about ten seconds. Confirm the physical
   picture before attempting desktop frames.
4. Request `debug.xefb_hdmi_mirror=1` for manual mirroring. This can show
   private desktop content on the connected display. Check visible motion,
   frame counts, drop counts and the panel. Use `debug.xefb_hdmi_mirror=0`
   to stop and verify `off`. A `retained` state requires investigation.
   The driver preserves pages if shutdown or unmapping is unconfirmed.

Each start obtains a new EDID and a fresh plan. The transmitter uses a spare
combo PLL, an independent pipe B and a 16 MiB reservation through the resident
GGTT allocator. It alternates two 8 MiB slots, copying completed linear
1920 × 1080 BGRA frames on the CPU. The cursor and overlays on separate
planes are outside that copy. This is a single-mode mirror. There is no
second macOS desktop, automatic resume, 4K signal or HDMI audio in this path.
The watchdog checks the link roughly every 100 ms. A missing first frame
for five seconds, repeated scanout stalls, hot unplug or a power transition
can stop transmission.

The passive status format is `v1 state reason sequence armed dropped level`.
States are `off`, `changing`, `bars`, `mirror` and `retained`. Counters
describe frame programming. Only a monitor observation confirms a picture.

### Inspecting a running system

The default inventory also decodes the historical sample if available.
Use `python3 -IB tools/hdmi_probe.py --mirror-status --audio-path` for
two additional passive checks. The first brackets the latest DDC sample
with status reads, refusing a transition, reset, inconsistent plan or
sequence mismatch. The second restricts codec addresses to the children
of one HDEF controller. Its text comparison accepts printable ASCII with
one optional trailing NUL in OSData. No raw token is exported. Matching
labels and advertised PCM do not identify a physical converter. These
options never write a sysctl, request DDC or issue HDA verbs.

On the matching Acer only, `python3 -IB tools/hdmi_probe.py --adlp-status`
requests two identical snapshots through the existing `debug.xefb_reg`
diagnostic. This changes the volatile offset selector, ending at SDEISR
after a successful read. It never writes hardware registers, reads GMBUS2,
starts DDC, changes a mode or requests an audio stream. Keep the selector
exclusive while sampling. A high HPD level alone establishes neither a
transition nor a usable display. An unavailable or unstable sample leaves
the rest of the inventory intact and reports an error.

[Reference revisions and licences](../../licenses/XeGfx-HDMI-references.txt)
