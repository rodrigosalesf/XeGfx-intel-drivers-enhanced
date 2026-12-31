#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Share GPU-written IOSurfaces with a separate system Core Image process."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from archive import command, prepare
from xe_images import INSTALLED_DRIVER, INSTALLED_LIB, check_translator, stage_translator


def require(ok, why):
    if not ok:
        raise RuntimeError(why)


def evidence(text, producer, consumer, private):
    require('is implemented in both' not in text and
            text.count('PASS single producer\n') == text.count('PASS single system consumer\n') == 1,
            'expected one provider per process')
    require('Core Image frames=8 pixels=245760 padding=65536 intentional=1\n' in text, 'missing completion')
    rows = re.findall(r'^frame=(\d+) wrong=0 views=0 padding=0 control=(\d+)$', text, re.M)
    require(text.count('frame=') == 9 and rows == [(str(n), str(int(n == 8))) for n in range(9)],
            'missing or unexpected frame or negative control')
    pair = re.findall(r'^pair (\d+) (\d+)$', text, re.M)
    require(len(pair) == 1 and pair[0][0] != pair[0][1] and '0' not in pair[0], 'expected two live surfaces')
    require('pipeline key: kernel ci_' in consumer, 'no Core Image GPU pipeline')
    for log, use_private in [(producer, private), (consumer, False)]:
        direct = set(re.findall(r"surface (\d+) 240x128 pitch 1024 plane 0/0 at \+0 -> an image in the surface's own pages", log))
        staged = set(re.findall(r'surface (\d+) .*?plane 0 -> a private image', log))
        want = set(pair[0])
        require((want <= staged and not want & direct) if use_private else
                (want <= direct and not want & staged), 'unconfirmed surface path')
    return {'frames': 8, 'pixels': 245760, 'padding_bytes': 65536, 'unexpected_differences': 0,
            'detected_control': 1, 'producer_private': private, 'consumer_private': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ['provider', 'translator', 'output']:
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(mode=0o700)
    selected, digest = prepare(args.provider, out)
    selected_id = stage_translator(args.translator, selected, out)
    system, installed = prepare(INSTALLED_DRIVER, out)
    system_id = stage_translator(INSTALLED_LIB, system, out)
    app = out / 'pair'
    command('/usr/bin/xcrun', 'clang', '-arch', 'x86_64', '-std=gnu11', '-O1',
            '-Wall', '-Wextra', '-Werror', '-mmacosx-version-min=26.0', '-fobjc-arc', '-fblocks',
            '-framework', 'Foundation', '-framework', 'CoreGraphics', '-framework', 'CoreImage',
            '-framework', 'Metal', '-framework', 'IOKit', '-framework', 'IOSurface',
            HERE / 'coreimage.m', '-o', app)
    summary = {'provider': digest, 'translator': selected_id, 'system_provider': installed,
               'system_translator': system_id}
    for name, private in [('host', False), ('private', True)]:
        home = out / name
        home.mkdir(mode=0o700)
        for directory in ('tmp', 'air', 'mesa', 'source-air', 'source-mesa'):
            (home / directory).mkdir(mode=0o700)
        source = home / 'producer.log'
        target = home / 'consumer.log'
        env = dict(PATH='/usr/bin:/usr/sbin:/bin:/sbin', HOME=str(home), LC_ALL='C',
                   TMPDIR=str(home / 'tmp') + '/', NVMTL_PROCESS_ENV='1', NMXVT='0',
                   NVMTL_AIRCACHE=str(home / 'air'), NVMTL_LOG_PATH=str(target),
                   NVMTL_NO_FAILED_AIR='1', MESA_SHADER_CACHE_DIR=str(home / 'mesa'),
                   CLANG_MODULE_CACHE_PATH=str(home / 'clang'))
        log = home / 'pair.log'
        print('RUN', name, flush=True)
        with log.open('wb') as stream:
            with subprocess.Popen([app, 'consume', system, selected, source, str(int(private))],
                                  cwd=home, env=env, stdout=stream, stderr=subprocess.STDOUT,
                                  start_new_session=True) as proc:
                try:
                    rc = proc.wait(timeout=90)
                except subprocess.TimeoutExpired:
                    os.killpg(proc.pid, signal.SIGKILL)
                    raise
        require(rc == 0, name + ' client failed')
        check_translator(selected_id, out, source)
        check_translator(system_id, out, target)
        require(sha256(selected.read_bytes()).hexdigest() == digest and
                sha256(system.read_bytes()).hexdigest() == installed, 'provider changed')
        summary[name] = evidence(*(p.read_text(errors='replace') for p in (log, source, target)), private)
        print('PASS', name, '245760 pixels, 65536 padding bytes, 1 intentional mismatch detected', flush=True)
    (out / 'summary.json').write_text(json.dumps(summary, indent=2, sort_keys=True) + '\n')


if __name__ == '__main__':
    main()
