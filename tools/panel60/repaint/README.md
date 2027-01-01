# XeGfx Repaint

A thin part of a title bar sometimes survives a fullscreen exit until
another window passes over it. This optional menu bar app asks the
compositor to refresh that area once. It leaves the driver, VBlank policy,
boot arguments and display settings alone. It cannot diagnose the cause of
stale pixels or make the application render faster.

## Scope and behavior

The active path requires one awake built-in 1920×1080 display at 1×, the
reference display 13 panel on the 46a3, stage 7 and the VBlank lab selector
at 1. The paired test drivers read `XeGfxVBlankLab` as a Boolean in the two
lab personalities. The accelerator only registers the selector on a matching
board with telemetry and the wait symbol. A value of 1 requests the new
wait path. Check `wait60` for actual confirmations. Stock personalities
remain unchanged. The app reads the selector and never writes it.

The app listens for active Space transitions. It samples the foreground
process's onscreen window geometry at most eight times per change. After a
fullscreen window disappears, two observations at least 110 ms apart must
show a regular window of the same process and no transient full-width bar.
A new Space cancels outstanding work. A change of process resets detection.
Screen sleep, a session change, or pausing closes the panel and clears
pending state. There is no permanent polling loop.

The refresh covers 48 points below the menu bar. A nonactivating,
click-through panel with black at 1/255 opacity appears for a requested
50 ms and closes. A small brightness change is possible. The app neither
captures pixels nor tracks key presses. Geometry and timings are only
printed in explicit `--trace` mode. Fullscreen implementations that stay in
the same Space or return in another process can miss automatic detection.

## Build and control

From the repository root on an Intel Mac with the macOS 26 SDK, choose an
unused output directory. The script builds and ad-hoc signs locally.

```sh
out="$(mktemp -d)"
bash tools/panel60/repaint/build.sh "$out/XeGfx Repaint.app"
"$out/XeGfx Repaint.app/Contents/MacOS/XeGfxRepaint" --check
```

To use the app, move it to your user Applications folder and open that
copy. Leave a running copy in place. The Portuguese menu has four controls.

- **Redesenhar faixa agora** requests one refresh on the eligible panel.
- **Pausar** suspends observation until **Retomar** or relaunch.
- **Abrir ao iniciar sessão** toggles the standard macOS login item.
  Disabled items may require approval in System Settings. Opening the app
  alone never registers it.
- **Encerrar XeGfx Repaint** quits for the current session. To remove it,
  first deselect login, then quit and remove the app.

From the installed copy, `--check` prints current eligibility and
`--login-status` reports the macOS registration state. `--enable-login`
and `--disable-login` change this user's login preference explicitly.
Do not enable a temporary build. A registration check cannot prove the
next login.

## Regression checks

Use the [runner](../../tests/README.md) with `--require panel_exit`,
`--require panel_exit_logs`, `--require build_panel_repaint` and
`--require build_panel_exit_checks`. CPU tests cover the geometry state
machine and invalid evidence. Compiling these targets does not start them.

The following manual checks open test windows and use ScreenCaptureKit
on a synthetic band of the display. Only use a dedicated, unobstructed
desktop with screen capture permission already granted. No image is saved.
Keep logs local. A notification or loss of focus can invalidate a run.
Do not disable notifications or discard unexpected pixels as a passing
result. Preserve the run and repeat under controlled conditions.

On the qualified system, quit any running copy before starting a separate
trace. Build both clients in a new folder as above. The video fixture
uses a local, silent test pattern. It needs FFmpeg with libx264.

```sh
bash tools/panel60/repaint/tests/build.sh "$out/checks"
cd "$out/checks"
ffmpeg -nostdin -v error -f lavfi -i 'testsrc2=size=1280x720:rate=30:duration=8' \
  -filter:v 'drawbox=0:0:iw:70:color=0xF20BB3:t=fill' -c:v libx264 \
  -preset ultrafast -crf 18 -threads 3 -pix_fmt yuv420p -an \
  -movflags +faststart -n media/test.mp4
./bandcheck >band.log
```

A valid band test has three on/off pairs, an unchanged control, 92,160
changed pixels per pulse, no changes in the next 24 rows and no residue.
The next example runs the local WebKit player. Keep the shell in the
checks directory. To test a native window, use a new trace with
`kind=native`, `mode=0` and `count=2`. Use a new directory for each trial.

```sh
kind=video
mode=3
count=3
(
  set -eu
  ../"XeGfx Repaint.app"/Contents/MacOS/XeGfxRepaint --trace >monitor.log &
  pid=$!
  trap 'kill "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true' EXIT
  "XeGfx Video Check.app/Contents/MacOS/transition" "$count" "$mode" >capture.log
)
```

Require a zero exit status from both fixtures. From the repository root,
verify the two logs against each other.

```sh
python3 -IB tools/panel60/repaint/tests/verify.py "$out/checks/capture.log" \
  "$out/checks/monitor.log" "$count" "$kind"
```

The verifier expects the measured 30-point menu layout. It checks the
magenta positive control, clean return and settled samples, continuing
video callbacks and one short pulse after each exit. It rejects an early,
repeated or missing pulse. No optical measurement or permanent driver fix
can be inferred from these software checks.
