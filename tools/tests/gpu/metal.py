#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run an offscreen Metal contract using two explicitly selected, signed images."""
import argparse
import json
from hashlib import sha256
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from archive import command, prepare
from xe_images import check_translator, stage_translator


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--provider', type=Path, required=True)
    cli.add_argument('--translator', type=Path, required=True)
    cli.add_argument('--output', type=Path, required=True)
    cli.add_argument('--suite', choices=['events', 'residency', 'surface', 'air', 'icb', 'sparse', 'stream', 'async', 'cadence', 'tile', 'tileflow', 'mesh', 'meshclock', 'meshguard'], required=True)
    args = cli.parse_args()
    out = args.output.resolve()
    out.mkdir(mode=0o700)
    provider, digest = prepare(args.provider, out)
    identity = stage_translator(args.translator, provider, out)
    app = out / 'client'
    display = (['-framework', 'CoreGraphics', '-framework', 'CoreVideo', '-Wno-deprecated-declarations']
               if args.suite == 'cadence' else [])
    source = 'mesh' if args.suite in ('meshclock', 'meshguard') else args.suite
    client = [app, provider]
    if args.suite == 'meshclock':
        client.append('--direct-only')
    elif args.suite == 'meshguard':
        client.append('--check-refusal')
    command('/usr/bin/xcrun', 'clang', '-arch', 'x86_64', '-std=gnu11', '-O1',
            '-Wall', '-Wextra', '-Werror', '-mmacosx-version-min=26.0',
            '-fobjc-arc', '-fblocks', '-framework', 'Foundation', '-framework', 'Metal',
            '-framework', 'IOKit', '-framework', 'IOSurface', *display, HERE / (source + '.m'), '-o', app)

    def run(name, *, seed=None, **options):
        home = out / name
        home.mkdir(mode=0o700)
        for directory in ('tmp', 'air', 'mesa'):
            (home / directory).mkdir(mode=0o700)
        if seed:
            seed(home)
        log = home / 'driver.log'
        env = dict(PATH='/usr/bin:/usr/sbin:/bin:/sbin', HOME=str(home), LC_ALL='C',
                   TMPDIR=str(home / 'tmp') + '/', NVMTL_PROCESS_ENV='1',
                   NVMTL_AIRCACHE=str(home / 'air'), NVMTL_LOG_PATH=str(log),
                   NVMTL_NO_FAILED_AIR='1', MESA_SHADER_CACHE_DIR=str(home / 'mesa'),
                   CLANG_MODULE_CACHE_PATH=str(home / 'clang'), **options)
        print('RUN', name, flush=True)
        timed = args.suite in ('stream', 'cadence', 'tileflow')
        process = subprocess.run(client, cwd=home, env=env, timeout=60,
                                 stdout=subprocess.PIPE if timed else None, text=True)
        if timed:
            print(process.stdout, end='', flush=True)
        check_translator(identity, out, log)
        if sha256(provider.read_bytes()).hexdigest() != digest:
            raise ValueError('provider changed during the test')
        if process.returncode:
            raise SystemExit(f'{args.suite}/{name} failed with status {process.returncode}')
        if timed:
            from stream_check import summarize, summarize_cadence, summarize_tileflow
            parse = {'stream': summarize, 'cadence': summarize_cadence,
                     'tileflow': summarize_tileflow}[args.suite]
            summary = parse(process.stdout)
            (home / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
            print('summary', json.dumps(summary, sort_keys=True))

    if args.suite == 'meshclock':
        run('direct', NVMTL_PIPELINE_THREADS='1')
        return
    if args.suite == 'meshguard':
        run('refusal', NVMTL_PIPELINE_THREADS='1')
        return
    if args.suite == 'mesh':
        run('bounded', NVMTL_PIPELINE_THREADS='1')
        return
    if args.suite == 'tileflow':
        run('bgra', NVMTL_TILE_SHADING='1')
        return
    if args.suite == 'tile':
        run('enabled', NVMTL_TILE_SHADING='1')
        run('default')
        return
    if args.suite == 'async':
        run('serial', NVMTL_PIPELINE_THREADS='1')
        run('default')
        return
    if args.suite == 'stream':
        run('pan', NVMTL_SPARSE_TEXTURES='1')
        return
    if args.suite == 'icb':
        from air_check import validate_icb
        run('cpu')
        for mode, options in [('default', {}), ('storage', {'NVMTL_TABLE_SSBO': '1'})]:
            run(mode, NVMTL_GPU_ICB='1', NVMTL_ICB_INDEX_CAP='32', **options)
            validate_icb(out / mode)
        return
    if args.suite == 'surface':
        run('cache-off', NVMTL_HOST_KEEP='0')
    run('default')
    if args.suite == 'air':
        from air_check import seed_specialization, validate_air
        validate_air(out / 'default')
        run('specialized', NVMTL_FC_SPEC='1')
        validate_air(out / 'specialized', builds=2)
        run('reload', seed=lambda home: seed_specialization(out / 'specialized', home),
            NVMTL_FC_SPEC='1')
        validate_air(out / 'reload', builds=0)
    if args.suite == 'sparse':
        run('tiles', NVMTL_SPARSE_TEXTURES='1')
    if args.suite == 'residency':
        run('check', NVMTL_USE_LIST='2')
        run('lists', NVMTL_USE_LIST='1')
    if args.suite == 'events':
        run('unfolded', NVMTL_G79_OFF='ev,sub', NVMTL_EVFOLD='0')


if __name__ == '__main__':
    main()
