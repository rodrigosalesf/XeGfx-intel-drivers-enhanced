#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare out-of-order AVPlayer seeks to software decode of local movies."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import statistics
import subprocess
import tempfile


TARGETS = [1, 28, 31, 62, 12, 59, 60, 29, 30, 74, 3, 89, 0, 61, 15, 87]


def verify(log, image, fmt, reference):
    images = re.findall(r'^xevt: decoder image (.*)$', log, re.M)
    if not images or set(images) != {str(image)}:
        raise ValueError('selected decoder did not start or another image started')
    if not re.search(r'^xevt: decodeFrame .* bytes -> 0, picture \d+, engine [\d.]+ ms$', log, re.M):
        raise ValueError('missing hardware decode')
    if re.findall(r'^PASS AVPlayer (.*)$', log, re.M) != [fmt] or 'FAIL ' in log:
        raise ValueError('incomplete player session')
    samples = []
    for line in log.splitlines():
        if not line.startswith('seek '):
            continue
        match = re.fullmatch(r'seek (\d+) sha256 ([a-f0-9]{64}) ms (\d+\.\d+) footprint (\d+)', line)
        if not match:
            raise ValueError('invalid seek record')
        index, digest, ms, footprint = match.groups()
        index, ms, footprint = int(index), float(ms), int(footprint)
        if index >= len(reference) or reference[index] != digest:
            raise ValueError(f'wrong picture for frame {index}')
        if not (0 < ms <= 5000 and footprint > 0):
            raise ValueError(f'timeout or missing memory reading for frame {index}')
        samples.append(dict(frame=index, ms=ms, footprint=footprint))
    if [s['frame'] for s in samples] != TARGETS:
        raise ValueError('wrong seek order/count')
    return samples


def fixture(root, name):
    """Closed GOPs with B pictures before and after each seek across an IDR."""
    hdr = name == 'main10'
    movie = root / (name + '.mp4')
    ff = ['ffmpeg', '-nostdin', '-loglevel', 'error', '-threads', '2', '-filter_threads', '1']
    params = 'b-adapt=0:open-gop=0:scenecut=0'
    if name == 'h264':
        encoder = ['-c:v', 'libx264', '-x264-params', params]
    else:
        encoder = ['-c:v', 'libx265', '-x265-params',
                   'pools=1:frame-threads=1:wpp=0:log-level=error:' + params, '-tag:v', 'hvc1']
    colour = ['-color_range', 'tv', '-colorspace', 'bt2020nc' if hdr else 'bt709',
              '-color_primaries', 'bt2020' if hdr else 'bt709', '-color_trc', 'smpte2084' if hdr else 'bt709']
    subprocess.run(ff + ['-f', 'lavfi', '-i', 'testsrc2=size=640x360:rate=30', '-an', '-frames:v', '90',
                         '-pix_fmt', 'yuv420p10le' if hdr else 'yuv420p'] + encoder + colour +
                   ['-preset', 'fast', '-g', '30', '-bf', '3', '-threads', '2', movie], timeout=60, check=True)
    info = subprocess.check_output(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
                                    'frame=pts_time,pict_type,key_frame', '-of', 'json', movie], timeout=15)
    frames = json.loads(info)['frames']
    if (len(frames) != 90 or not any(f['pict_type'] == 'B' for f in frames) or
            [i for i, f in enumerate(frames) if f['key_frame']] != [0, 30, 60] or
            any(abs(float(f['pts_time']) - i / 30) > .000001 for i, f in enumerate(frames))):
        raise ValueError('unexpected frame order, rate or GOP structure')
    output = subprocess.check_output(ff + ['-hwaccel', 'none', '-i', movie, '-pix_fmt', 'p010le' if hdr else 'nv12',
                                           '-f', 'framehash', '-hash', 'sha256', '-'], timeout=30, text=True)
    hashes = re.findall(r',\s*([a-f0-9]{64})$', output, re.M)
    if len(hashes) != 90 or len(set(hashes)) != 90:
        raise ValueError('bad reference sequence')
    return movie, frames, hashes


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--bin', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    a = p.parse_args()
    if not os.geteuid() or subprocess.check_output(
            ['/usr/sbin/sysctl', '-n', 'debug.xegfx_stage'], timeout=5).strip() != b'7':
        raise SystemExit('requires non-root XeGfx stage 7')
    lib = (a.bin / 'libnmxvt.dylib').resolve(strict=True)
    subprocess.run(['/usr/bin/codesign', '--verify', '--strict', lib], check=True, timeout=15)
    identity = hashlib.sha256(lib.read_bytes()).hexdigest()
    print('libnmxvt sha256', identity, flush=True)
    out = a.output.resolve()
    out.mkdir(mode=0o700)
    exe = out / 'player'
    subprocess.run(['xcrun', 'clang', '-fobjc-arc', '-fblocks', '-Wall', '-Wextra', '-Werror', '-O1',
                    '-framework', 'AVFoundation', '-framework', 'CoreMedia', '-framework', 'CoreVideo',
                    '-framework', 'Foundation', Path(__file__).with_suffix('.m'), '-o', exe], timeout=60, check=True)
    with tempfile.TemporaryDirectory(dir=out) as d:
        env = dict(PATH='/usr/bin:/bin:/usr/sbin:/sbin', HOME=d, XEVT_LOG='1', XEVIDEO_DIRECT='1')
        for name in ('h264', 'hevc', 'main10'):
            movie, frames, reference = fixture(Path(d), name)
            fmt = 'x420' if name == 'main10' else '420v'
            run = subprocess.run([exe, lib, movie, fmt], env=env, cwd=d, stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT, timeout=105, text=True)
            (out / (name + '.log')).write_text(run.stdout)
            run.check_returncode()
            samples = verify(run.stdout, lib, fmt, reference)
            result = dict(lib_sha256=identity, fmt=fmt, frames=frames, reference=reference, seeks=samples)
            (out / (name + '.json')).write_text(json.dumps(result, indent=2) + '\n')
            latency = statistics.median(s['ms'] for s in samples)
            print(f'PASS {name} {fmt} {len(samples)} exact seeks, median {latency:.3f} ms', flush=True)
    if hashlib.sha256(lib.read_bytes()).hexdigest() != identity:
        raise ValueError('decoder image changed')


if __name__ == '__main__':
    main()
