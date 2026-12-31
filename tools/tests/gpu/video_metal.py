#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Send XeGfx VideoToolbox output to a separately staged Metal consumer."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from archive import command, prepare
from xe_images import check_translator, stage_translator


def require(ok, why):
    if not ok:
        raise RuntimeError(why)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('provider', 'translator', 'bin', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    ff = shutil.which('ffmpeg')
    require(ff, 'FFmpeg with libx264 and libx265 is required')
    out = args.output.resolve()
    out.mkdir(mode=0o700)
    provider, digest = prepare(args.provider, out)
    ident = stage_translator(args.translator, provider, out)
    decoder = (args.bin / 'libnmxvt.dylib').resolve(strict=True)
    command('/usr/bin/codesign', '--verify', '--strict', decoder)
    require(command('/usr/bin/lipo', '-archs', decoder) == 'x86_64', 'decoder architecture')
    dec_hash = sha256(decoder.read_bytes()).hexdigest()
    print('decoder', command('/usr/bin/xcrun', 'dwarfdump', '-u', decoder).split()[1],
          'sha256', dec_hash, flush=True)
    app = out / 'client'
    command('/usr/bin/xcrun', 'clang', '-arch', 'x86_64', '-std=gnu11', '-O1',
            '-Wall', '-Wextra', '-Werror', '-mmacosx-version-min=26.0', '-fobjc-arc',
            '-fblocks', '-framework', 'Foundation', '-framework', 'IOKit',
            '-framework', 'Metal', '-framework', 'IOSurface', '-framework', 'CoreVideo',
            '-framework', 'CoreMedia', '-framework', 'AVFoundation', '-framework', 'VideoToolbox',
            HERE / 'video_metal.m', '-o', app)
    summary = {'provider_sha256': digest, 'translator': ident, 'decoder_sha256': dec_hash, 'tests': {}}

    def ffmpeg(*options):
        subprocess.run([ff, '-nostdin', '-loglevel', 'error', '-filter_threads', '2',
                        '-threads', '2', *options], check=True, timeout=90)

    def exercise(name, movie, raw, width, height, bits, count, direct, private, corrupt=False):
        home = out / name
        home.mkdir(mode=0o700)
        for sub in ('tmp', 'air', 'mesa'):
            (home / sub).mkdir(mode=0o700)
        log = home / 'driver.log'
        env = dict(PATH='/usr/bin:/usr/sbin:/bin:/sbin', HOME=str(home), LC_ALL='C',
                   TMPDIR=str(home / 'tmp') + '/', NVMTL_PROCESS_ENV='1', NMXVT='0',
                   NVMTL_AIRCACHE=str(home / 'air'), NVMTL_LOG_PATH=str(log),
                   NVMTL_NO_FAILED_AIR='1', MESA_SHADER_CACHE_DIR=str(home / 'mesa'),
                   CLANG_MODULE_CACHE_PATH=str(home / 'clang'), XEVT_LOG='1',
                   XEVIDEO_DIRECT=str(direct), NVMTL_NO_SURFACE_HOST=str(private))
        print('RUN', name, flush=True)
        transcript = home / 'client.log'
        with transcript.open('wb') as stream:
            with subprocess.Popen([app, provider, decoder, movie, raw, str(count), str(bits)],
                                  cwd=home, env=env, stdout=stream, stderr=subprocess.STDOUT,
                                  start_new_session=True) as proc:
                try:
                    rc = proc.wait(timeout=90)
                except subprocess.TimeoutExpired:
                    os.killpg(proc.pid, signal.SIGKILL)
                    raise
        text = transcript.read_text(errors='replace')
        check_translator(ident, out, log)
        require(sha256(provider.read_bytes()).hexdigest() == digest and
                sha256(decoder.read_bytes()).hexdigest() == dec_hash, 'images changed')
        require('PASS single renderer\n' in text and 'is implemented in both' not in text and
                re.findall(r'xevt: decoder image (.+)', text) == [str(decoder)], name + ' image identity')
        if corrupt:
            require(rc == 1 and 'frame=0 Y index=0 ' in text and
                    f'frame=0 UV index={width*height} ' in text and
                    '2 mismatches\n' in text, 'corruption was not detected in both planes')
            summary['tests'][name] = {'intentional_mismatches': 2}
            print('PASS detected one wrong luma and one wrong chroma value', flush=True)
            return
        samples = width * height * count * 3 // 2
        require(rc == 0 and f'decoded={width}x{height} frames={count} errors=0' in text and
                f'video={width}x{height} bits={bits} frames={count} samples={samples}\n' in text,
                name + ' VT transfer or Metal readback failed')
        require(re.findall(r'(\d+) frames, (\d+) errors; (\d+) direct copies in the process', text)
                == [(str(count), '0', str(count * direct))], name + ' decoder path')
        ids = re.findall(r'^frame=(\d+) surface=(\d+)$', text, re.M)
        require([int(f) for f, _ in ids] == list(range(count)), name + ' missing surface')
        driver = log.read_text(errors='replace')
        aliases = set(re.findall(r"surface (\d+) .*?plane ([01])/2 at \+\d+ -> an image in the surface's own pages", driver))
        staged = set(re.findall(r'surface (\d+) .*?plane ([01]) -> a private image', driver))
        expected = {(s, plane) for _, s in ids for plane in ('0', '1')}
        require((not aliases and staged == expected) if private else (not staged and aliases == expected),
                name + ' unexpected renderer path')
        summary['tests'][name] = {'frames': count, 'samples': samples, 'mismatches': 0,
                                  'decoder_direct': count * direct, 'metal_direct': count * (1-private),
                                  'distinct_surfaces': len(expected) // 2, 'bits': bits,
                                  'bt2020_pq_checked': bits == 10}
        print('PASS', name, count, 'frames,', samples, 'components bit-exact', flush=True)

    with tempfile.TemporaryDirectory(dir=out) as temp:
        for name, w, h, bits, frames in [('avc', 854, 480, 8, 4), ('hevc', 1920, 1080, 8, 4),
                                        ('pq', 3840, 2160, 10, 3)]:
            movie, raw = Path(temp) / (name + '.mp4'), Path(temp) / (name + '.bin')
            # At most four frames. The plugin logs the first eight direct plane imports.
            options = (['-c:v', 'libx264', '-preset', 'veryfast', '-threads', '2', '-bf', '0']
                       if name == 'avc' else ['-c:v', 'libx265', '-preset', 'ultrafast', '-threads', '2',
                                              '-x265-params', 'pools=2:frame-threads=1:log-level=error:bframes=0',
                                              '-tag:v', 'hvc1'])
            if bits == 10:
                options += ['-color_primaries', 'bt2020', '-color_trc', 'smpte2084', '-colorspace', 'bt2020nc']
            ffmpeg('-f', 'lavfi', '-i', f'testsrc2=size={w}x{h}:rate=30', '-frames:v', str(frames),
                   '-pix_fmt', 'yuv420p10le' if bits == 10 else 'yuv420p', *options, movie)
            ffmpeg('-hwaccel', 'none', '-i', movie, '-pix_fmt', 'p010le' if bits == 10 else 'nv12',
                   '-f', 'rawvideo', raw)
            exercise(name, movie, raw, w, h, bits, frames, 1, 0)
            if name in ('avc', 'pq'):
                exercise(name + '-private', movie, raw, w, h, bits, frames, 1, 1)
            if name == 'avc':
                exercise('avc-staged', movie, raw, w, h, bits, frames, 0, 0)
                damaged = bytearray(raw.read_bytes())
                damaged[0] ^= 1
                damaged[w * h] ^= 1
                raw.write_bytes(damaged)
                exercise('avc-corrupt', movie, raw, w, h, bits, frames, 1, 0, corrupt=True)
    (out / 'summary.json').write_text(json.dumps(summary, indent=2, sort_keys=True) + '\n')


if __name__ == '__main__':
    main()
