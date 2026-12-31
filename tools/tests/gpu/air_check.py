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
    if data.startswith(b'SPC1'):
        table = struct.unpack_from('<I', data, 4)[0]
        if not table or table % 20 or table > len(data) - 28:
            raise ValueError('invalid constant table')
        data = data[8+table:]
    if len(data) % 4 or data[:4] != b'\x03\x02\x23\x07':
        raise ValueError('expected SPIR-V')
    return data, table // 20


def validate_air(home):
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
    if spec or len([m for m in modules if m['stage'] == 'fc1']) != 2:
        raise ValueError('expected two function-constant variants')
    (home / 'modules.json').write_text(json.dumps(modules, sort_keys=True, indent=2) + '\n')
    print('PASS spirv-val Vulkan 1.3', len(modules), 'modules', flush=True)
