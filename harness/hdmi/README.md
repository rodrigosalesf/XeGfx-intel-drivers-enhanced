# HDMI and audio contracts

Run `bash harness/hdmi/run.sh` for the ten portable C++17 programs.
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

The model covers fixed native HDMI on DDI B with an identified DDC pin,
8-bit RGB and a verified 38.4 MHz reference. It intersects firmware, source
and sink limits. 3840 × 2160 at 60 Hz needs a 594 MHz budget and SCDC at
both ends. Lower advertised timings can qualify independently. DP, USB-C,
eDP, DVI, LSPCON and ambiguous routes stay outside this path.

The display owner must serialize the connector, provide live HPD, power,
clock and link evidence and revoke ownership at every hotplug and power
transition. Each adapter must enforce ownership and deadlines internally.
The hardware adapters for extended DDC, SCDC, external scanout and HDA
remain open work. Tests issue no hardware commands.

On macOS, `python3 -IB tools/hdmi_probe.py` reads a filtered inventory.
It emits no display names, EDIDs, serials or IORegistry paths. A failed
source yields `null`, an error category and a nonzero exit. Empty arrays
mean no matching entries were observed. The optional `xeintelfbhdmiinfo=1`
diagnostic only reports a valid route when a Display 13 panel path already
reads its VBT. A route cannot establish a live signal or audible playback.

[Reference revisions and licences](../../licenses/XeGfx-HDMI-references.txt)
