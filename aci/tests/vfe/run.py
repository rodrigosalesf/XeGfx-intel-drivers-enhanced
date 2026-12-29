#!/usr/bin/python3 -IB
"""ACI-R1. Local real-GPU regression probes for the historical VFE correctness bugs."""
import argparse
import hashlib
import itertools
import json
import os
import plistlib
import re
import shutil
import subprocess as sp
import sys
import tempfile
from pathlib import Path

SRC = Path(__file__).resolve().parent
sys.path.insert(0, str(SRC.parents[2] / "tools/tests/gpu"))
from xe_images import stage_translator, check_translator

DRIVER = 'NVMTLDriverXe'
ALIAS = ('direct-write', 'direct-unknown', 'write-write', 'write-unknown', 'read-write',
         'read-unknown', 'read-readwrite', 'unknown-write', 'unknown-unknown', 'target-write')
MATRIX = ('root', 'view', 'read-then-write', 'repeat-binding', 'replace-alias', 'paired',
          'explicit-switch', 'write-read-write', 'array-switch', 'return-to-root', 'partial-return',
          'move-slot', 'next-slot', 'unbind', 'unbind-range', 'view-switch', 'new-encoder')
SCENES = ('root', 'alias', 'view', 'switch', 'replace')
GLASS = ('root', 'alias', 'reader', 'explicit', 'srgb')
FORMATS = ('BGRA', 'RGBA')
N = 4

def require(ok, message):
    if not ok:
        raise ValueError(message)

def cmd(*args, **kwargs):
    return sp.check_output(args, text=True, timeout=90, **kwargs).strip()

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def dump(path, value):
    with path.open('x') as f:
        json.dump(value, f, indent=2, sort_keys=True)
        f.write('\n')

def host():
    devs = plistlib.loads(sp.check_output(['/usr/sbin/ioreg', '-a', '-r', '-c', 'XeGfxResident'], timeout=10))
    require(len(devs) == 1 and devs[0]['XeGfxProbe']['device-id'] == 0x46a3, 'XeGfxProbe 46a3')
    require(cmd('/usr/sbin/sysctl', '-n', 'debug.xegfx_stage') == '7', 'XeGfx stage 7')
    require(cmd('/usr/bin/uname', '-m') == 'x86_64', 'Intel only')
    return {'device': '46a3', 'stage': 7, 'os': cmd('/usr/bin/sw_vers', '-buildVersion')}

def plan(glass):
    yield 'aliases', 'iosurface_alias', []
    yield 'matrix', 'bindings', ['matrix']
    for scene in SCENES:
        yield 'layers-' + scene, 'camadas', [str(N), scene]
    if glass:
        for case, fmt in itertools.product(GLASS, FORMATS):
            yield f'glass-{case}-{fmt}', 'glass', [case, fmt, '640', '96', '2']

def build(client, tmp, env):
    flags = ['/usr/bin/xcrun', 'clang', '-O2', '-fobjc-arc', '-fblocks', '-std=gnu11',
             '-arch', 'x86_64', '-Wall', '-Wextra', '-Werror', '-mmacosx-version-min=26.0',
             '-I' + str(tmp), SRC / (client + '.m'), '-o', tmp / client]
    for lib in ('Foundation', 'IOKit', 'Metal', 'IOSurface', 'QuartzCore', 'CoreGraphics', 'ImageIO'):
        flags += ['-framework', lib]
    if client == 'glass':
        (tmp / 'Glass.h').write_text(cmd('/usr/bin/xxd', '-i', 'Glass.metal', cwd=SRC))
    cmd(*flags, env=env)
    cmd('/usr/bin/codesign', '-fs', '-', tmp / client)
    cmd('/usr/bin/codesign', '--verify', '--strict', tmp / client)

def prepare(provider, helpers, tmp):
    src = provider.resolve(strict=True)
    if src.is_dir():
        src = src / 'Contents' / 'MacOS' / DRIVER
    cmd('/usr/bin/codesign', '--verify', '--strict', src)
    require(cmd('/usr/bin/lipo', '-archs', src) == 'x86_64', 'wrong architecture')
    uid = cmd('/usr/bin/xcrun', 'dwarfdump', '-u', src).split()[1]
    require(re.fullmatch('[0-9A-F-]{36}', uid), 'missing Mach-O UUID')
    info = {'uuid': uid, 'sha256': sha(src)}
    # Use a signed bundle in situ. A bare build can use adjacent verified runtime helpers.
    if src.name == DRIVER and all((src.parent / x).exists() for x in ('air-runtime', 'nvmtl-air-dis')):
        staged = src
    else:
        aux = (helpers or Path('/Library/GPUBundles/NVMTLDriverXe.bundle/Contents/MacOS')).resolve(strict=True)
        staged = tmp / DRIVER
        shutil.copyfile(src, staged)
        staged.chmod(0o700)
        cmd('/usr/bin/codesign', '--verify', '--strict', staged)
        for x in ('air-runtime', 'nvmtl-air-dis'):
            (tmp / x).symlink_to((aux / x).resolve(strict=True))
    require(sha(staged) == info['sha256'], 'copied provider differs')
    for helper in ('air-runtime/libLLVM.dylib', 'air-runtime/libzstd.1.dylib', 'nvmtl-air-dis'):
        cmd('/usr/bin/codesign', '--verify', '--strict', staged.parent / helper)
    return staged, info

def execute(opts):
    require(os.geteuid() != 0, 'run as the normal user')
    machine = host()
    out = opts.output.absolute()
    require(not out.is_symlink(), 'fresh directory required')
    out.mkdir(mode=0o700)
    out = out.resolve()
    with tempfile.TemporaryDirectory(prefix='.lab-', dir=out) as folder:
        tmp = Path(folder)
        provider, identity = prepare(opts.provider, opts.helpers, tmp)
        identity["translator"] = stage_translator(opts.translator, provider, tmp)
        for sub in ('tmp', 'aircache', 'spvcache', 'mesa'):
            (tmp / sub).mkdir(mode=0o700)
        env = dict(PATH='/usr/bin:/bin:/usr/sbin:/sbin', LC_ALL='C', HOME=str(tmp),
                   TMPDIR=str(tmp / 'tmp') + '/', LAB_SIBLING='1', LAB_PROVIDER_EXE=str(provider),
                   LAB_UUID=identity['uuid'], NVMTL_AIRCACHE=str(tmp / 'aircache'),
                   MESA_SHADER_CACHE_DIR=str(tmp / 'mesa'), CLANG_MODULE_CACHE_PATH=str(tmp / 'modules'))
        for name in opts.disable:
            require(re.fullmatch(r'XEGFX_(?:ACI|VFE)_[A-Z0-9_]{1,45}', name), 'unexpected test switch')
            env[name] = '0'
        clients = sorted({c for _, c, _ in plan(opts.glass)})
        for client in clients:
            build(client, tmp, env)
        dump(out / 'provider.json', dict(identity, **machine, glass=opts.glass, disabled=opts.disable,
                                         clients={c: sha(tmp / c) for c in clients}))
        for name, client, args in plan(opts.glass):
            sub = out / name
            sub.mkdir(mode=0o700)
            if opts.translator:
                env.update(NVMTL_PROCESS_ENV='1', NVMTL_LOG_PATH=str(tmp / (name + '.log')),
                           NVMTL_NO_FAILED_AIR='1')
            try:
                task = sp.run([tmp / client] + args, cwd=sub, timeout=90, capture_output=True, text=True, env=env)
            except sp.TimeoutExpired:
                raise ValueError('timeout in ' + name)
            (sub / 'raw.jsonl').write_text(task.stdout)
            if task.stderr:
                (sub / 'stderr.txt').write_text(task.stderr.replace(folder, '<lab>'))
            check_translator(identity['translator'], tmp, tmp / (name + '.log'))
            dump(sub / 'run.json', {'client':client,'args':args,'code':task.returncode,
                                    'translator':identity['translator']})
            require(task.returncode in (0,1) and 'implemented in both' not in task.stderr,
                    f'{name}: client exited {task.returncode}, see stderr')
            print(f'{name}  rc={task.returncode}', flush=True)
        require(sha(provider) == identity['sha256'] and host() == machine, 'provider or host changed')
    result = audit(out)
    dump(out / 'summary.json', result)
    return result

def audit(out):
    ident = json.loads((out / 'provider.json').read_text())
    result = {'uuid': ident['uuid'], 'sha256':ident['sha256'], 'failed':[], 'tests':{}}
    for name, client, args in plan(ident['glass']):
        root = out / name
        inv = json.loads((root / 'run.json').read_text())
        require(inv['client'] == client and inv['args'] == args, name + ' invocation')
        require(inv.get('translator') == ident.get('translator'), name + ' translator')
        rows = [json.loads(x) for x in (root / 'raw.jsonl').read_text().splitlines()]
        require(rows and rows.pop() == {'type':'driver','uuid':ident['uuid'],'local':True,'images':1},name + ' UUID')
        def sums(*keys):
            return {k:sum(r[k] for r in rows) for k in keys}
        summary = {}
        if name == 'aliases':
            expected = set(itertools.product(ALIAS, ('BGRA8','RGBA8')))
            for r in rows:
                expected.remove((r['scenario'],r['format']))
                require(r['type']=='pixels' and r['completed']==2 and r['pixels']==8648, 'alias geometry')
            require(not expected, 'missing alias cases')
            summary = sums('completed','pixels','incorrect','untouched','border_bytes_changed','padding_bytes_changed')
            failed = any(summary[k] for k in ('incorrect','border_bytes_changed','padding_bytes_changed'))
        elif name == 'matrix':
            expected = set(itertools.product(MATRIX,FORMATS,range(3),range(2)))
            for r in rows:
                expected.remove((r['case'],r['format'],r['groups'],r['round']))
                count = 5 if r['case']=='repeat-binding' else 2 if r['case'] in ('paired','move-slot') else 1
                require(r['type']=='frame' and (r['width'],r['height'],r['targets'],r['pixels'])==
                        (98,50,count,96*48*count), 'bad matrix geometry')
                require(0<=r['old']+r['older_write']<=r['bad']<=r['pixels'] and r['probe_bad'] in (0,1),
                        'inconsistent matrix results')
            require(not expected, 'missing matrix cases')
            fields = ('pixels','bad','old','older_write','probe_bad','guard')
            summary = sums(*fields)
            summary['cases'] = {case:{k:sum(r[k] for r in rows if r['case']==case) for k in fields}
                                for case in MATRIX}
            failed = summary['bad'] or summary['probe_bad'] or summary['guard']
        elif name.startswith('layers-'):
            require(len(rows)==N and len({r['input'] for r in rows})==N, name+' motion')
            for i,r in enumerate(rows):
                require(r['type']=='frame' and r['frame']==i and r['case']==args[1] and r['providers']==1 and
                        r['moved']>500 and r['pixels']==r['opaque']==640*360, name+' scene geometry')
                require(0<=r['unchanged']+r['prepass_pixels']<=r['bad']<=r['pixels'] and
                        (r['max_error']>1)==bool(r['bad']), name+' invalid reference')
            summary = sums('pixels','bad','guard','unchanged','prepass_pixels')
            summary['peak'] = max(r['max_error'] for r in rows)
            failed = summary['bad'] or summary['guard']
        else:
            case = rows.pop(0)
            require(case['type']=='case' and [case['scenario'],case['format']]==args[:2], 'wrong glass case')
            require(len(rows)==2 and all(r['type']=='frame' and r['index']==i and r['sampled']==640*96 and
                                       r['full'] for i,r in enumerate(rows)), 'glass geometry')
            summary = sums('sampled','source_bad','blend_bad','alpha_bad','reversals','guard')
            summary['peak'] = max(r['max_error'] for r in rows)
            summary['steps_min'] = min(r['step_count'] for r in rows)
            failed = any(summary[k] for k in ('source_bad','blend_bad','alpha_bad','reversals','guard')) or (
                summary['steps_min']<(145 if args[0]=='srgb' else 200))
        require(inv['code']==int(bool(failed)),name+' inconsistent process status')
        if failed:
            result['failed'].append(name)
        result['tests'][name] = dict(summary,rows=len(rows))
    result['pass'] = not result['failed']
    return result

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('provider', type=Path, help='NVMTLDriverXe, a bundle, or "audit"')
    p.add_argument('output', type=Path, help='new output directory or existing evidence with audit')
    p.add_argument('--glass',action='store_true',help='include sRGB and alpha tests')
    p.add_argument('--helpers',type=Path,help='runtime helpers directory for a standalone Mach-O')
    p.add_argument('--disable',action='append',default=[],help='set one local XEGFX_ACI_* or XEGFX_VFE_* switch to 0')
    p.add_argument('--translator', type=Path, help='signed candidate libnvmtl_translate.dylib')
    opts = p.parse_args()
    report = audit(opts.output) if str(opts.provider)=='audit' else execute(opts)
    print('UUID',report['uuid'],'PASS' if report['pass'] else 'FAIL',' '.join(report['failed']))
    return 0 if report['pass'] else 1

if __name__=='__main__':
    try:
        sys.exit(main())
    except (ValueError,KeyError,TypeError,IndexError,OSError,sp.SubprocessError) as ex:
        print('Invalid or incomplete VFE run:',ex,file=sys.stderr)
        sys.exit(2)
