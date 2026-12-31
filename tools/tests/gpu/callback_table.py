#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compile the callback fixture with the selected translator and run it on ANV."""
import argparse
import ctypes as c
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import struct
import subprocess

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
FIXTURE = ROOT / 'translator/translator/src/native/tests/callback_table.ll'


def require(ok, why):
    if not ok:
        raise RuntimeError(why)


def translate(lib, ll):
    call = lib.nvmtl_translate
    call.argtypes = (c.c_char_p, c.c_char_p, c.POINTER(c.c_void_p), c.POINTER(c.c_size_t), c.c_char_p, c.c_size_t)
    call.restype = c.c_int
    free = lib.nvmtl_translate_free
    free.argtypes = c.c_void_p, c.c_size_t
    free.restype = None
    buf, size, err = c.c_void_p(), c.c_size_t(), c.create_string_buffer(8192)
    rc = call(ll.encode(), b'kernel', c.byref(buf), c.byref(size), err, len(err))
    if rc:
        require(not buf.value and not size.value, 'output on translation error')
        return None, err.value.decode(errors='replace')
    try:
        require(buf.value and 20 <= size.value <= 65536 and size.value % 4 == 0, 'invalid module size')
        return c.string_at(buf, size.value), None
    finally:
        if buf.value:
            free(buf, size.value)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('translator', 'vk-include', 'output'):
        parser.add_argument('--' + arg, type=Path, required=True)
    args = parser.parse_args()
    require(os.geteuid() != 0 and subprocess.check_output(
            ['/usr/sbin/sysctl', '-n', 'debug.xegfx_stage']).strip() == b'7', 'requires XeGfx stage 7')
    out = args.output.resolve()
    out.mkdir(mode=0o700)
    path = args.translator.resolve(strict=True)
    subprocess.run(['/usr/bin/codesign', '--verify', '--strict', path], check=True, timeout=30)
    digest = sha256(path.read_bytes()).hexdigest()
    print('translator sha256', digest, flush=True)
    lib = c.CDLL(str(path))
    ll = FIXTURE.read_text()
    store = 'store i32 7, ptr addrspace(1) %buffer, align 4'
    require(ll.count(store) == 1, 'fixture changed')
    mutation = ll.replace(store, store + '\n  store ptr addrspace(1) %buffer, ptr %slot_alias, align 8')
    refused, error = translate(lib, mutation)
    require(refused is None and 'addresses nothing' in error, 'ambiguous cursor must be refused')
    print('PASS mutable table refused', flush=True)
    spv, error = translate(lib, ll)
    require(spv is not None, 'read-only table refused: ' + str(error))
    shader = out / 'callback.spv'
    shader.write_bytes(spv)
    subprocess.run(['spirv-val', '--target-env', 'vulkan1.3', shader], check=True, timeout=20)
    asm = subprocess.check_output(['spirv-dis', '--raw-id', shader], text=True, timeout=20)
    (out / 'callback.spvasm').write_text(asm)
    require('OpMemoryModel PhysicalStorageBuffer64' in asm and
            'OpCapability PhysicalStorageBufferAddresses' in asm and
            re.findall(r'OpDecorate %\d+ Binding (\d+)', asm) == ['640'] and
            re.findall(r'OpDecorate %\d+ DescriptorSet (\d+)', asm) == ['0'] and
            sorted(re.findall(r'OpDecorate %\d+ SpecId (\d+)', asm)) == ['0', '1', '2'] and
            asm.count('OpStore ') == 1, 'unexpected shader interface')
    # Compile only this validated test module into the short-lived client.
    words = struct.unpack('<' + 'I' * (len(spv)//4), spv)
    (out / 'callback_spv.h').write_text('static const uint32_t shader[] = {\n' +
        ',\n'.join(', '.join(hex(w) for w in words[i:i+8]) for i in range(0, len(words), 8)) + '\n};\n')
    app = out / 'callback'
    subprocess.run(['xcrun', 'clang', '-arch', 'x86_64', '-O1', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                    '-Wno-missing-field-initializers', '-I' + str(args.vk_include), '-I' + str(out),
                    HERE / 'callback_table.c', '-o', app], timeout=45, check=True)
    result = subprocess.check_output([app], cwd=out, timeout=45, text=True, env={
        'PATH': '/usr/bin:/bin:/usr/sbin:/sbin', 'HOME': str(out), 'MESA_SHADER_CACHE_DIR': str(out)})
    print(result, end='', flush=True)
    require(sha256(path.read_bytes()).hexdigest() == digest, 'translator changed')
    require('PASS slot=1 value=7 trials=4 bytes_per_trial=4096 unexpected=0\n' in result, 'incomplete execution')
    (out / 'summary.json').write_text(json.dumps({'translator': digest, 'spv': sha256(spv).hexdigest(),
        'fixture': sha256(ll.encode()).hexdigest(), 'mutable_refused': True, 'trials': 4,
        'value': 7, 'slot': 1, 'unexpected_changes': 0}, indent=2) + '\n')


if __name__ == '__main__':
    main()
