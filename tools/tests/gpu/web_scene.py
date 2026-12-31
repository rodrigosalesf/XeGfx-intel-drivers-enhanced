#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Offscreen WebGL and canvas readback or main display timing, using the installed stack."""
import argparse
from collections import Counter
from html import unescape
import json
import math
import os
import pwd
from pathlib import Path
import plistlib
import re
import statistics
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent


def timing(times):
    return dict(median_ms=round(statistics.median(times), 4),
                p95_ms=round(sorted(times)[math.ceil(.95*len(times))-1], 4),
                max_ms=round(max(times), 4))


def validate(result, engine):
    if result.get('error'):
        raise ValueError(result['error'])
    for name, expected in dict(frames=64, pixels=128*72*64, badGL=0, badCopy=0, guards=2).items():
        if type(result.get(name)) is not int or result[name] != expected:
            raise ValueError(f'{name} {result.get(name)} expected {expected}')
    device = result.get('renderer', '').lower()
    if not device or any(x in device for x in ('swiftshader', 'software', 'llvmpipe')):
        raise ValueError('no hardware renderer identified')
    if engine == 'chrome' and not ('intel' in device and 'angle metal renderer' in device):
        raise ValueError('Chrome did not select the Intel Metal backend')
    times = result.get('times', [])
    if (len(times) != 64 or not any(times[1:]) or
            any(type(t) not in (float, int) or not math.isfinite(t) or t < 0 for t in times)):
        raise ValueError('missing or invalid readback timing')
    return dict(first_ms=round(times[0], 4), **timing(times[1:]))


def display(log):
    lines = log.splitlines()
    h = re.fullmatch(r'main ([1-9]\d*x[1-9]\d*) internal=([01]) nominal=([0-9.]+)', lines[0]) if lines else None
    if not h or len(lines) != 241:
        raise ValueError('incomplete main display capture')
    rate = float(h.group(3))
    if not 1 <= rate <= 1000:
        raise ValueError('unusable nominal rate')
    calls, outputs, videos = [], [], []
    for i, row in enumerate(lines[1:], 1):
        number, call, output, video = row.split()
        values = list(map(float, [call, output, video]))
        if number != str(i) or any(not math.isfinite(t) or t <= 0 for t in values):
            raise ValueError('missing or invalid display timestamp')
        for array, value in zip([calls, outputs, videos], values):
            array.append(value)
    return dict(resolution=h.group(1), internal=bool(int(h.group(2))), hz=rate, intervals=len(calls),
                callback=timing(calls), predicted=timing(outputs), video=timing(videos),
                long_callbacks=sum(t>1500/rate for t in calls), long_outputs=sum(t>1500/rate for t in outputs))


def check_client(out, code, stderr, *, engine):
    # A valid DOM can precede a watchdog exit. Record only known categories,
    # never a profile path, the user's environment or raw browser output.
    fields = {
        'watchdog': 'Teardown watchdog expired',
        'invalid_mailbox': 'Invalid mailbox.',
        'overlay_errors': 'SharedImageManager::ProduceOverlay:',
        'gpu_crashes': 'GPU process exited unexpectedly',
    }
    problems = {k: stderr.count(v) for k, v in fields.items()}
    cv_errors = [int(x) for x in re.findall(
        r'CVDisplayLinkCreateWithCGDisplay failed\. CVReturn: (-?\d+)', stderr)]
    sources = Counter(re.findall(r'ERROR:([\w./-]+\.(?:cc|mm|cpp)):\d+', stderr))
    problems['graphics_errors'] = sum(n for name, n in sources.items()
                                      if name.startswith(('gpu/', 'components/viz/')))
    report = dict(exit=code, display_link_errors=cv_errors, error_sources=sources, **problems)
    (out / 'client.json').write_text(json.dumps(report, indent=2) + '\n')
    # Only headless Chrome can report a virtual display with no CGDisplayID.
    unexpected = any(engine != 'chrome' or value != -6670 for value in cv_errors)
    if code or unexpected or any(problems.values()):
        raise RuntimeError(f'client failed {report}')
    return report


def parse_scene(raw, engine):
    if engine == 'chrome':
        matches = re.findall(r'<pre id="result">(.*?)</pre>', raw, flags=re.DOTALL)
        if len(matches) != 1:
            raise ValueError('expected one WebGL result')
        raw = unescape(matches[0])
    result = json.loads(raw)
    if not isinstance(result, dict):
        raise ValueError('missing WebGL result object')
    return result


def chrome_client(executable, tmp):
    # A fake HOME can trigger the macOS missing-keychain dialog. Isolate the
    # browser profile instead, and use Chromium's own browser-test keychain.
    profile = tmp / 'profile'
    if profile.exists() or profile.is_symlink() or not tmp.is_absolute():
        raise ValueError('expected a new private Chrome profile')
    env = dict(HOME=pwd.getpwuid(os.getuid()).pw_dir, PATH='/usr/bin:/bin:/usr/sbin:/sbin')
    # Request the compositor output before shutdown, in addition to the DOM.
    # No startup tab, listener or external URL is needed.
    command = [executable, '--headless', '--no-first-run', '--no-default-browser-check',
               '--use-mock-keychain', '--disable-background-networking', '--disable-sync',
               '--disable-component-update', '--disable-extensions',
               '--user-data-dir=' + str(profile), '--dump-dom', '--window-size=128,72',
               '--force-device-scale-factor=1', '--screenshot=' + str(tmp / 'surface.png'),
               (HERE / 'probe.html').as_uri()]
    return command, env


def check_surface(tmp, out):
    image = tmp / 'surface.png'
    if image.is_symlink() or not image.is_file() or not 0 < image.stat().st_size <= 256*1024:
        raise ValueError('missing or invalid compositor image')
    checker = out / 'web_surface'
    subprocess.run(['xcrun', 'clang', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                    HERE / 'web_surface.c', '-framework', 'CoreGraphics', '-framework',
                    'CoreFoundation', '-framework', 'ImageIO', '-o', checker], check=True, timeout=60)
    subprocess.run([checker, image], check=True, timeout=10)
    image.rename(out / image.name)


def run(engine, out, chrome):
    html = HERE / 'probe.html'
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        if engine == 'chrome':
            executable = chrome.resolve(strict=True)
            # Require the installed application and its nested code. Leave its
            # profile, bundle metadata, signature and system settings alone.
            if executable.parts[-3:] != ('Contents', 'MacOS', 'Google Chrome'):
                raise ValueError('expected the Google Chrome bundle executable')
            bundle = executable.parents[2]
            info = bundle / 'Contents/Info.plist'
            requirement = ('anchor apple generic and identifier "com.google.Chrome" '
                           'and certificate leaf[subject.OU] = "EQHXZ8M8AV"')
            subprocess.run(['/usr/bin/codesign', '--verify', '--deep', '-R=' + requirement,
                            bundle], check=True, timeout=120)
            version = plistlib.loads(info.read_bytes())['CFBundleShortVersionString']
            command, env = chrome_client(executable, Path(tmp))
        else:
            env = dict(PATH='/usr/bin:/bin:/usr/sbin:/sbin', TMPDIR=tmp + '/')
            exe = out / engine
            flags = ['xcrun', 'clang', '-Wall', '-Wextra', '-Werror', '-O2', '-o', exe]
            if engine == 'webkit':
                flags += ['-fobjc-arc', '-fblocks', '-framework', 'Cocoa', '-framework', 'WebKit', HERE / 'webkit.m']
                command = [exe, html]
            else:
                flags += ['-std=c11', '-Wno-deprecated-declarations', '-framework', 'CoreGraphics',
                          '-framework', 'CoreVideo', HERE / 'display_link.c']
                command = [exe]
            subprocess.run(flags, check=True, timeout=60)
        proc = subprocess.run(command, cwd=tmp, env=env, capture_output=True, text=True, timeout=65)
        client = check_client(out, proc.returncode, proc.stderr, engine=engine)
        if engine == 'display':
            (out / 'intervals.txt').write_text(proc.stdout)
            return display(proc.stdout)
        result = parse_scene(proc.stdout, engine)
        if engine == 'chrome':
            if plistlib.loads(info.read_bytes())['CFBundleShortVersionString'] != version:
                raise ValueError('Chrome changed during measurement')
            result['chrome_version'] = version
        result['display_link_errors'] = client['display_link_errors']
        (out / 'readback.json').write_text(json.dumps(result, indent=2) + '\n')
        summary = validate(result, engine)
        if engine == 'chrome':
            check_surface(Path(tmp), out)
            summary.update(chrome_version=version, composited_frame=63, composited_pixels=128*72)
        return dict(renderer=result['renderer'], frames=result['frames'], pixels_per_path=result['pixels'],
                    display_link_errors=result['display_link_errors'], **summary)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--engine', choices=('webkit', 'chrome', 'display'), required=True)
    p.add_argument('--chrome', type=Path)
    p.add_argument('--output', type=Path, required=True)
    args = p.parse_args()
    if not os.geteuid() or subprocess.check_output(
            ['/usr/sbin/sysctl', '-n', 'debug.xegfx_stage'], timeout=5).strip() != b'7':
        raise SystemExit('requires non-root XeGfx stage 7')
    if args.engine == 'chrome' and not args.chrome:
        p.error('missing Chrome executable')
    out = args.output.resolve()
    out.mkdir(mode=0o700)
    result = run(args.engine, out, args.chrome)
    (out / 'summary.json').write_text(json.dumps(result, indent=2) + '\n')
    print('PASS installed', args.engine, json.dumps(result))


if __name__ == '__main__':
    main()
