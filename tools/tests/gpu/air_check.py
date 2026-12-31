# SPDX-License-Identifier: BSD-2-Clause
"""Verify the translated modules actually produced by the GPU client."""
from hashlib import sha256
import json
import struct
import subprocess


def unpack(path):
    blob = path.read_bytes()
    if len(blob) < 36:
        raise ValueError('short shader cache entry')
    magic, size, digest = struct.unpack('<4sIQ', blob[-16:])
    data = blob[:-16]
    # Same on-disk footer as nvmtl_cache_file.h. Always verify it before
    # looking through an optional function specialization table.
    value = 1469598103934665603
    for byte in data:
        value = ((value ^ byte) * 1099511628211) & ((1 << 64) - 1)
    if (magic, size, digest) != (b'VCF1', len(data), value):
        raise ValueError('invalid shader cache footer')
    table = 0
    if path.name.split('.')[1] == 'low1':
        data = data[16:]  # Four alignment/guard words precede the lowered module.
    elif data.startswith(b'SPC1'):
        table = struct.unpack_from('<I', data, 4)[0]
        if not table or table % 20 or table > len(data) - 28:
            raise ValueError('invalid constant table')
        data = data[8+table:]
    if len(data) % 4 or data[:4] != b'\x03\x02\x23\x07':
        raise ValueError('expected SPIR-V')
    return data, table // 20


def seed_specialization(source, destination):
    # Supply only the unspecialized modules to a new process. A cached
    # concrete shader could hide a broken table or disk reload.
    cache = destination / 'spvcache'
    cache.mkdir(mode=0o700)
    for path in (source / 'spvcache').glob('*.kernel.*.c3.spv'):
        if unpack(path)[1]:
            (cache / path.name).write_bytes(path.read_bytes())


def validate_air(home, *, builds=None):
    cache = home / 'spvcache'
    modules = []
    ops = set()
    for path in sorted(cache.glob('*.c3.spv')):
        stage = path.name.split('.')[1]
        if stage not in ('kernel', 'fc1'):
            continue
        data, constants = unpack(path)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.3', '-'], input=data, check=True, timeout=20)
        text = subprocess.check_output(['spirv-dis', '-'], input=data, timeout=20).decode()
        if 'OpEntryPoint GLCompute' not in text:
            raise ValueError('unexpected entry point')
        actual = {w for w in text.split() if w.startswith(('OpAtomic', 'OpImageTexelPointer',
                                                           'OpGroupNonUniform', 'OpSpecConstant'))}
        ops |= actual
        modules.append(dict(stage=stage, sha256=sha256(data).hexdigest(), constants=constants,
                            instructions=sorted(actual)))
    expected = {'OpAtomicIAdd', 'OpImageTexelPointer', 'OpGroupNonUniformShuffle',
                'OpGroupNonUniformShuffleXor', 'OpGroupNonUniformIAdd', 'OpAtomicSMin',
                'OpAtomicSMax', 'OpAtomicCompareExchange', 'OpAtomicLoad', 'OpAtomicStore'}
    if expected - ops:
        raise ValueError('missing instructions: ' + ', '.join(sorted(expected - ops)))
    spec = [m for m in modules if m['constants']]
    variants = [m for m in modules if m['stage'] == 'fc1']
    if len(variants) != 5 or len({m['sha256'] for m in variants}) != 5:
        raise ValueError('expected five distinct function-constant variants')
    if builds is None:
        if spec:
            raise ValueError('unexpected shared specialization module')
    else:
        if sorted(m['constants'] for m in spec) != [1, 4] or any(
                'OpSpecConstant' not in m['instructions'] for m in spec):
            raise ValueError('missing scalar, vector or optional function constant')
        log = (home / 'driver.log').read_text(errors='replace')
        if ('NVMTL_FC_SPEC=1' not in log or 'one-module path declined' in log or
                log.count('fc spec: made the one module') != builds):
            raise ValueError('unexpected specialization build, fallback or cache miss')
    (home / 'modules.json').write_text(json.dumps(modules, sort_keys=True, indent=2) + '\n')
    print('PASS spirv-val Vulkan 1.3', len(modules), 'modules,', len(spec), 'shared', flush=True)


def validate_icb(home):
    log = (home / 'driver.log').read_text(errors='replace')
    table = 'STORAGE buffer' if home.name == 'storage' else 'UNIFORM_BUFFER_DYNAMIC'
    if f'address table (binding 640) is a {table}' not in log:
        raise ValueError('address table mode did not take effect')
    if (log.count('indirect dispatch(es) recorded') < 2 or log.count('indirect draw(s) recorded') < 2
            or log.count('replayed 0 of 4 slot(s)') < 2 or log.count('0 armed slot(s) of 4') < 2):
        raise ValueError('missing GPU replay or unexpected CPU commands')
    if any(token in log for token in ('tables could not be prepared', 'GPU record array of',
                                      'only CPU replay', 'address lowering REFUSED')):
        raise ValueError('indirect resource setup failed')
    seen = set()
    modules = []
    for path in sorted((home / 'spvcache').glob('*.c3.spv')):
        stage = path.name.split('.')[1]
        if stage not in ('kernel', 'vertex', 'fragment', 'low1'):
            continue
        data, _ = unpack(path)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.3', '--scalar-block-layout', '-'],
                       input=data, timeout=20, check=True)
        text = subprocess.check_output(['spirv-dis', '-'], input=data, timeout=20).decode()
        if stage == 'low1':
            bindings = {line.split()[-1] for line in text.splitlines() if ' Binding ' in line}
            if bindings != {'640'}:
                raise ValueError('expected the address table for all ICB stages')
            for name in ('encode_slots', 'fill_slot', 'make_draws', 'positions', 'paint'):
                if f'"{name}"' in text:
                    seen.add(name)
        modules.append(dict(stage=stage, sha256=sha256(data).hexdigest()))
    if len(seen) != 5:
        raise ValueError('missing lowered ICB stages')
    (home / 'modules.json').write_text(json.dumps(modules, sort_keys=True, indent=2) + '\n')
    print('PASS GPU command stream, five stages, spirv-val Vulkan 1.3', len(modules),
          'modules', flush=True)
