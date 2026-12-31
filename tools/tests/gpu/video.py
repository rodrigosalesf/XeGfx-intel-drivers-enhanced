#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Validate the local VideoToolbox dylib on synthetic video. Requires XeGfx stage 7 and FFmpeg."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def hdr_evidence(txt, reference, frames):
    """Verify the synthetic testsrc2 sequence, including loop boundaries."""
    require((frames, len(reference)) in ((12, 12), (9000, 90)), 'unexpected HDR fixture')
    timing = re.findall(r'^timing (\d+) samples, (\d+) consecutive PTS at 30 fps$', txt, re.M)
    require(timing == [(str(frames), str(frames))], 'HDR timestamps')
    # 97 and 90 are coprime. Cover all positions of the original clip even
    # though only about one percent of the long output is mapped on the CPU.
    samples = list(range(1, frames + 1, 1 if frames == 12 else 97))
    if samples[-1] != frames:
        samples.append(frames)
    rows = re.findall(r'^check frame=(\d+) 3840x2160 ([0-9a-f]{32})$', txt, re.M)
    require(len(rows) == len(samples) == txt.count('check frame='), 'HDR sample count')
    for (actual, digest), n in zip(rows, samples):
        require(int(actual) == n and digest == reference[(n - 1) % len(reference)],
                f'HDR output differs from P010 reference at picture {n}')
    points = re.findall(r'^memory frame=(\d+) footprint=(\d+)$', txt, re.M)
    expected = [1, frames] if frames == 12 else [1, 120, *range(300, frames + 1, 300)]
    require([int(n) for n, _ in points] == expected and len(points) == txt.count('memory frame=')
            and all(int(b) > 0 for _, b in points), 'HDR memory samples')
    end = re.findall(r'^(\d+) pictures: .* 0 errors, footprint=(\d+)$', txt, re.M)
    require(len(end) == 1 and int(end[0][0]) == frames and int(end[0][1]) > 0,
            'HDR footprint after invalidation')
    return {'checked_pts': frames, 'sampled_frames': samples, 'reference_frames': len(reference),
            'phys_footprint_bytes': {f: int(n) for f, n in points},
            'after_invalidation_bytes': int(end[0][1])}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--bin', type=Path, required=True, help='signed outputs of video/build.sh')
    p.add_argument('--output', type=Path, required=True, help='new local evidence directory')
    p.add_argument('--long-hdr', action='store_true', help='add 9000 frames at 3840x2160, about 1 GB temporary')
    args = p.parse_args()
    require(os.geteuid() != 0 and subprocess.check_output(
            ['/usr/sbin/sysctl', '-n', 'debug.xegfx_stage']).strip() == b'7', 'requires XeGfx stage 7 as a normal user')
    exe = args.bin.resolve(strict=True)
    lib = exe / 'libnmxvt.dylib'
    ff = shutil.which('ffmpeg')
    require(ff, 'ffmpeg required with libx265, libvpx-vp9 and libaom-av1')
    out = args.output.resolve()
    out.mkdir(mode=0o700)
    hashes = {}
    for name in [lib.name, 'xevtencdylib', 'xevtmovdylib', 'xevtvp9dylib']:
        subprocess.run(['/usr/bin/codesign', '--verify', '--strict', exe / name], check=True, timeout=30)
        hashes[name] = hashlib.sha256((exe / name).read_bytes()).hexdigest()
    summary = {'sha256': hashes, 'tests': {}}
    with tempfile.TemporaryDirectory(dir=out) as temp:
        root = Path(temp)

        def run(name, cmd, **flags):
            env = {k: os.environ[k] for k in ('PATH', 'HOME', 'TMPDIR') if k in os.environ}
            env.update(LC_ALL='C', XEVT_LOG='1', **flags)
            result = subprocess.run(cmd, cwd=root, env=env, capture_output=True, text=True, timeout=420)
            txt = result.stdout + result.stderr
            (out / (name + '.log')).write_text(txt)
            require(result.returncode == 0, name + ' failed, see log')
            return txt

        def ffmpeg(name, args):
            return run(name, [ff, '-nostdin', '-loglevel', 'error', '-filter_threads', '2', '-threads', '2'] + args)

        def passed(name, msg):
            print(name, msg, flush=True)
            summary['tests'][name] = msg

        def hdr_reference(path, count):
            txt = ffmpeg(path + '-ref', ['-i', path, '-pix_fmt', 'p010le', '-f', 'framemd5', '-'])
            digests = re.findall(r',\s*24883200,\s*([0-9a-f]{32})$', txt, re.M)
            require(len(digests) == count and len(set(digests)) == count, path + ' P010 reference')
            return digests

        def decode(name, tool, src, ref, frames, direct, hdr=None):
            extra = {'XEVT_REQUIRE_HDR10': '1', 'NOMD5': '1', 'XEVT_HDR_PROBE': str(frames)} if hdr else {}
            txt = run(name, [exe / tool, src, ref], XEVIDEO_DIRECT=str(direct), **extra)
            require('xevt: decoder image ' + str(lib) + '\n' in txt, name + ' wrong provider')
            counts = re.findall(r'(\d+) frames, (\d+) errors; (\d+) direct copies in the process', txt)
            require(counts == [(str(frames), '0', str(frames * direct))], name + ' copy counts')
            if tool == 'xevtvp9dylib':
                require(f'output {frames} IOSurface' in txt and
                        f'hw yes, {frames} samples, {frames} pictures, {frames} of {frames} MD5 match, 0 errors' in txt, name)
            else:
                require('decoder: XeGfx registered, hardware yes' in txt and
                        f'output {frames} pictures, {frames} IOSurface, {frames if hdr else 0} HDR10, 0 errors' in txt, name)
                if hdr:
                    summary.update(hdr_evidence(txt, hdr, frames))
                else:
                    require(f'{frames} samples, {frames} pictures (reference {frames}), {frames} bit-exact, 0 different, 0 errors' in txt, name)
            passed(name, f'{frames} IOSurface, {frames * direct} direct, ' + (
                f"PQ/BT.2020, {frames} PTS, {len(summary['sampled_frames'])} P010 matches" if hdr else 'bit-exact'))

        def preroll(name, tool, src, ref, frames, direct):
            # Zero-based decode indices. No B frames in these fixtures.
            rows = (root / ref).read_text().splitlines()
            visible = rows[5:9] + rows[10:14] + rows[17:]
            n = frames - 9
            require(len(visible) == n, name + ' preroll reference')
            expected = name + '.md5'
            (root / expected).write_text('\n'.join(visible) + '\n')
            txt = run(name, [exe / tool, src, expected], XEVIDEO_DIRECT=str(direct), XEVT_PREROLL='1')
            require('xevt: decoder image ' + str(lib) + '\n' in txt and
                    'preroll 9 empty callbacks\n' in txt, name + ' delivery')
            if tool == 'xevtvp9dylib':
                require(f'output {n} IOSurface' in txt and
                        f'hw yes, {frames} samples, {n} pictures, {n} of {n} MD5 match, 0 errors' in txt, name)
            else:
                require('decoder: XeGfx registered, hardware yes' in txt and
                        f'output {n} pictures, {n} IOSurface, 0 HDR10, 0 errors' in txt and
                        f'{frames} samples, {n} pictures (reference {n}), {n} bit-exact, 0 different, 0 errors' in txt, name)
            counts = re.findall(r'(\d+) frames, (\d+) errors; (\d+) direct copies in the process', txt)
            require(counts == [(str(frames), '0', str(n * direct))], name + ' preroll copies: ' + str(counts))
            passed(name, f'{frames} decoded, 9 hidden, {n} bit-exact, {n * direct} direct')

        def testsrc(size, count, fmt):
            return ['-f', 'lavfi', '-i', 'testsrc2=size=' + size + ':rate=30', '-frames:v', str(count), '-pix_fmt', fmt]

        def hevc10(size, count, path):
            ffmpeg('generate-' + path, testsrc(size, count, 'yuv420p10le') + [
                '-c:v', 'libx265', '-preset', 'ultrafast', '-threads', '2', '-x265-params',
                'pools=2:frame-threads=1:log-level=error:bframes=0', '-tag:v', 'hvc1',
                '-color_primaries', 'bt2020', '-color_trc', 'smpte2084', '-colorspace', 'bt2020nc', path])

        for codec in ('vp9', 'av1'):
            for depth in (8, 10):
                key = f'{codec}-{depth}'
                fmt = 'yuv420p10le' if depth == 10 else 'yuv420p'
                encoder = (['-c:v', 'libaom-av1', '-cpu-used', '8', '-row-mt', '1'] if codec == 'av1'
                           else ['-c:v', 'libvpx-vp9', '-deadline', 'realtime', '-cpu-used', '7'])
                ffmpeg(key + '-source', testsrc('640x360', 30, fmt) + encoder + [
                    '-lag-in-frames', '0', '-threads', '2', '-g', '15', '-b:v', '1500k', '-f', 'ivf', key + '.ivf'])
                txt = ffmpeg(key + '-reference', ['-i', key + '.ivf', '-pix_fmt', fmt, '-f', 'framemd5', '-'])
                rows = re.findall(r',\s*([0-9a-f]{32})$', txt, re.M)
                require(len(rows) == 30, key + ' missing reference')
                (root / (key + '.md5')).write_text('\n'.join(rows) + '\n')
                for direct in (0, 1):
                    decode(f'{key}-{direct}', 'xevtvp9dylib', key + '.ivf', key + '.md5', 30, direct)
                    preroll(f'preroll-{key}-{direct}', 'xevtvp9dylib', key + '.ivf', key + '.md5', 30, direct)

        ffmpeg('input', testsrc('1920x1080', 60, 'nv12') + ['-f', 'rawvideo', 'frame.nv12'])
        for codec, tag in [('h264', 'avc'), ('hevc', 'hevc')]:
            name = 'encode-' + codec
            txt = run(name, [exe / 'xevtencdylib', codec, 'frame.nv12', '1920', '1080', 'out.' + codec, '10000', '60'])
            require('xevtenc: encoder image ' + str(lib) + '\n' in txt and '60 in, 60 out,' in txt
                    and '0 errors' in txt and 'encoder: org.xegfx.videoencoder.' + tag in txt, name)
            passed(name, '60 encoded')
            ffmpeg('remux-' + codec, ['-r', '30', '-f', codec, '-i', 'out.' + codec, '-c', 'copy'] +
                   (['-tag:v', 'hvc1'] if codec == 'hevc' else []) + [codec + '.mp4'])
        hevc10('1920x1080', 60, 'hevc10.mp4')
        for codec in ('h264', 'hevc', 'hevc10'):
            txt = run(codec + '-ref', [exe / 'xevtmovdylib', codec + '.mp4', 'ref', codec + '.md5'])
            require('decoder: Apple, hardware no' in txt and '60 samples, 60 pictures, 0 errors' in txt, codec + ' reference')
            for direct in (0, 1):
                decode(f'{codec}-{direct}', 'xevtmovdylib', codec + '.mp4', codec + '.md5', 60, direct)
                preroll(f'preroll-{codec}-{direct}', 'xevtmovdylib', codec + '.mp4', codec + '.md5', 60, direct)

        hevc10('3840x2160', 12, 'pool.mp4')
        txt = run('hdr-pool', [exe / 'xevtmovdylib', 'pool.mp4', 'check'], XEVT_REQUIRE_HDR10='1',
                  NOMD5='1', XEVIDEO_DIRECT='1', XEVT_HOLD_PICTURES='1', XEVT_HDR_PROBE='12')
        require('xevt: decoder image ' + str(lib) + '\n' in txt and 'hardware yes' in txt and
                'output 12 pictures, 12 IOSurface, 12 HDR10, 0 errors' in txt and
                '12 frames, 0 errors; 12 direct copies in the process' in txt, 'pool fixture')
        held = re.findall(r'client held 12 distinct surfaces, (\d+) IOSurface bytes', txt)
        cached = re.findall(r'xehost: released (\d+) cached imports, (\d+) IOSurface bytes', txt)
        require(len(held) == len(cached) == 1, 'pool accounting')
        count, retained = map(int, cached[0])
        extent = int(held[0])
        require(extent % 12 == 0 and extent > 256 << 20 and
                count == (256 << 20) // (extent // 12) and retained == count * (extent // 12),
                f'pool retained {count} imports using {retained} bytes of {extent}')
        summary['pool'] = {'surfaces': 12, 'client_bytes': extent, 'cached_surfaces': count, 'cached_bytes': retained}
        summary['pool'].update(hdr_evidence(txt, hdr_reference('pool.mp4', 12), 12))
        passed('hdr-pool', f'12 direct, 12 PTS and P010 matches, {count} cached, {retained} IOSurface bytes')

        if args.long_hdr:
            hevc10('3840x2160', 90, 'short.mp4')
            ffmpeg('loop', ['-stream_loop', '99', '-i', 'short.mp4', '-c', 'copy', '-tag:v', 'hvc1', 'long.mp4'])
            decode('hdr-4k', 'xevtmovdylib', 'long.mp4', 'check', 9000, 1, hdr=hdr_reference('short.mp4', 90))

    require(all(hashlib.sha256((exe / k).read_bytes()).hexdigest() == v for k, v in hashes.items()), 'images changed')
    (out / 'summary.json').write_text(json.dumps(summary, indent=2, sort_keys=True) + '\n')


if __name__ == '__main__':
    main()
