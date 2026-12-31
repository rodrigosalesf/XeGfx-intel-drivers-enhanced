#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build and test a local XeGfx plugin on an active XeGfx Mac, without installing it.

python3 archive.py --provider /path/to/NVMTLDriverXe.bundle
python3 archive.py --provider /path/to/plugin/NVMTLDriver --output /new/path
"""
import argparse
import hashlib
import json
import re
import os
from pathlib import Path
import plistlib
import shutil
import struct
import subprocess
import tempfile
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from xe_images import stage_translator, check_translator

DRIVER = 'NVMTLDriverXe'
SYSTEM = Path('/Library/GPUBundles/NVMTLDriverXe.bundle/Contents/MacOS')
SOURCE = Path(__file__).resolve().with_name('archive.m')


def command(*argv):
    return subprocess.check_output(argv, text=True, timeout=30).strip()


def prepare(src, out):
    if os.geteuid() == 0 or command('/usr/sbin/sysctl', '-n', 'debug.xegfx_stage') != '7':
        raise SystemExit('Requires a non-root test process on a stage 7 XeGfx Mac')
    src = src.resolve(strict=True)
    if src.is_dir():
        src = src / 'Contents/MacOS' / DRIVER
    if command('/usr/bin/lipo', '-archs', src) != 'x86_64':
        raise SystemExit('Expected an x86_64 XeGfx plugin')
    # A signed bundle includes Info.plist in its signature. Keep it intact.
    if src.name == DRIVER and (src.parent / 'air-runtime').exists():
        staged = src
    else:
        staged = out / DRIVER
        shutil.copyfile(src, staged)
        staged.chmod(0o700)
        if staged.read_bytes() != src.read_bytes():
            raise SystemExit('Staged image mismatch')
        for name in ('air-runtime', 'nvmtl-air-dis'):
            helper = src.parent / name
            if not helper.exists():
                helper = SYSTEM / name
            (out / name).symlink_to(helper.resolve(strict=True))
    for image in (staged, staged.parent / 'air-runtime/libLLVM.dylib',
                  staged.parent / 'air-runtime/libzstd.1.dylib', staged.parent / 'nvmtl-air-dis'):
        command('/usr/bin/codesign', '--verify', '--strict', image)
    uuid = command('/usr/bin/xcrun', 'dwarfdump', '-u', staged).split()[1]
    digest = hashlib.sha256(staged.read_bytes()).hexdigest()
    print('provider', uuid, 'sha256', digest, flush=True)
    return staged, digest


def stages(blob):
    # OpEntryPoint (15) identifies the actual stage. A magic word alone
    # is insufficient proof that there is a serialized module.
    if len(blob) < 24 or len(blob) % 4 or blob[:4] != b'\x03\x02\x23\x07':
        return set()
    words = struct.unpack('<%dI' % (len(blob) // 4), blob)
    found = set()
    i = 5
    while i < len(words):
        length, opcode = words[i] >> 16, words[i] & 65535
        if not length or length > len(words) - i:
            return set()
        if opcode == 15 and length >= 4:
            found.add(words[i+1])
        i += length
    return found


def rewrite(tree, visit):
    if isinstance(tree, bytes):
        return visit(tree)
    if isinstance(tree, list):
        return [rewrite(v, visit) for v in tree]
    if isinstance(tree, dict):
        return {k: rewrite(v, visit) for k, v in tree.items()}
    return tree


def checksum(tree):
    # Match the documented record order independently of plist encoding.
    # Update the checksum for *compatible-shaped* negative controls. Otherwise
    # a test could pass solely because the integrity check noticed the edit.
    def digest(blob):
        return hashlib.sha256(blob).hexdigest()
    fields = [tree['version']]
    if tree['version'] == 3:
        fields.extend((tree['bindingABI'], tree['translator'], tree['lowering']))
    fields.extend((tree['driver'], digest(tree['native'])))
    for key, modules in sorted(tree['modules'].items()):
        fields.extend((key, len(modules)))
        fields.extend(map(digest, modules))
    return digest(json.dumps(fields, separators=(',', ':')).encode('ascii'))


def incompatible(tree):
    if tree.get('bindingABI') != 1 or tree['checksum'] != checksum(tree):
        raise ValueError('Unexpected binding ABI or archive checksum')
    cases = {}
    for name, pos in (('vendor', 8), ('device', 12), ('uuid', 16)):
        blob = bytearray(tree['native'])
        blob[pos] ^= 1
        cases['foreign-' + name] = dict(tree, native=bytes(blob))
    cases['foreign-driver'] = dict(tree, driver=tree['driver'] ^ 1)
    cases['foreign-bindings'] = dict(tree, bindingABI=2)
    cases['foreign-translator'] = dict(tree, translator='uuid-' + 'f' * 32)
    cases['foreign-lowering'] = dict(tree, lowering='changed-passes')
    old = dict(tree, version=2)
    del old['bindingABI'], old['translator'], old['lowering']
    cases['legacy-without-identity'] = old
    for item in cases.values():
        item['checksum'] = checksum(item)
    return cases


def fixtures(path):
    tree = plistlib.loads(path.read_bytes())
    if not isinstance(tree, dict):
        raise ValueError('Expected a XeGfx property-list archive')
    models, caches = set(), set()

    def damage(blob):
        flags = stages(blob)
        if flags:
            models.update(flags)
            return b'\x00' * 4 + blob[4:]
        # VkPipelineCacheHeaderVersionOne is 32 bytes with vendor, device
        # and pipelineCacheUUID. Report a header-only cache separately.
        if len(blob) >= 32:
            h, v, vendor, device = struct.unpack_from('<4I', blob)
            if h == 32 and v == 1 and vendor == 0x8086 and device and any(blob[16:32]):
                # The Mesa revision pinned in g15/compilar/fontes.sh stores
                # object count after the header. Its empty cache is 36 bytes.
                # See src/vulkan/runtime/vk_pipeline_cache.c, GetPipelineCacheData.
                count = struct.unpack_from('<I', blob, 32)[0] if len(blob) >= 36 else 0
                caches.add((len(blob), count))
        return blob

    damaged = rewrite(tree, damage)
    cases = {'missing': None, 'truncated': path.read_bytes()[:19],
             'unknown-version': dict(tree, version=0x7ffffffe),
             'without-payloads': rewrite(tree, lambda _: b'')}
    if models:
        cases['damaged-modules'] = damaged
        raw=tree.get('native')
        if isinstance(raw,bytes) and len(raw)>48:
            cases['damaged-cache']=dict(tree,native=raw[:-1]+bytes([raw[-1]^1]))
            cases['damaged-uuid']=dict(tree,native=raw[:16]+bytes(16)+raw[32:])
            cases['damaged-version']=dict(tree,driver=-1)
            cases['wrong-entries']=dict(tree,modules=[0])
            cases['wrong-record']=dict(tree,modules={'0'*64:[0]})
    else:
        # A manifest alone must never satisfy a strict archive lookup.
        # This control is already exercised by the positive round trip.
        cases.pop('without-payloads')
    if tree.get('version') == 3:
        cases.update(incompatible(tree))
    paths = []
    for name, data in cases.items():
        p = path.with_name(name)
        if data is not None:
            p.write_bytes(data if isinstance(data, bytes) else plistlib.dumps(data, fmt=plistlib.FMT_BINARY))
        paths.append(p)
    modules = {0, 4, 5}.issubset(models)
    native = any(n > 48 and 0 < count <= (n - 36) // 12 for n, count in caches)
    print('archive_bytes', path.stat().st_size, 'version', tree.get('version'), flush=True)
    print('PASS' if modules else 'FAIL', 'SPIR-V execution models', sorted(models), flush=True)
    print('PASS' if native else 'FAIL', 'Intel VkPipelineCache (bytes, objects)', sorted(caches), flush=True)
    if caches and not native:
        print('No usable shader objects in Vulkan pipeline cache', flush=True)
    return paths, modules and native


def validate_pair(first, second):
    if (not first or not second or first['uuid'] == second['uuid'] or
            first['sha256'] == second['sha256']):
        raise ValueError('Two distinct signed translator binaries are required')


def cache_tag(log):
    tag, = re.findall(r'translate: opened .*? \(cache tag ([^)]+)\)', log.read_text(errors='replace'))
    if not tag or tag == 'untagged':
        raise ValueError('Missing translator cache identity')
    return tag


def run(src, out, translator=None, check_abi=False, peer=None):
    if peer:
        for direction, first, second in [('primary', translator, peer), ('reverse', peer, translator)]:
            print('direction', direction, flush=True)
            folder = out / direction
            folder.mkdir(mode=0o700)
            status = round_trip(src, folder, first, check_abi, second)
            if status:
                return status
        return 0
    return round_trip(src, out, translator, check_abi)


def round_trip(src, out, translator, check_abi, peer=None):
    provider, expected = prepare(src, out)
    identity = stage_translator(translator, provider, out)
    if peer:
        # Use identical standalone driver bytes. Resolve each translator
        # beside a separate copy, never beside an installed plugin.
        alternate = out / 'alternate'
        alternate.mkdir(mode=0o700)
        other, digest = prepare(src, alternate)
        if digest != expected or other.parent != alternate or provider.parent != out:
            raise ValueError('A standalone plugin is required for binary isolation')
        second = stage_translator(peer, other, alternate)
        validate_pair(identity, second)
    app = out / 'archive-test'
    command('/usr/bin/xcrun', 'clang', '-arch', 'x86_64', '-std=gnu11', '-O1',
            '-Wall', '-Wextra', '-Werror', '-mmacosx-version-min=15.0',
            '-fobjc-arc', '-fblocks', '-framework', 'Foundation', '-framework', 'Metal',
            '-framework', 'IOKit', SOURCE, '-o', app)
    payload = out / 'archive.plist'

    def phase(mode, files, driver=provider, image=identity, root=out):
        home = out / mode
        home.mkdir(mode=0o700)
        for folder in ('tmp', 'mesa', 'aircache', 'spvcache'):
            (home / folder).mkdir(mode=0o700)
        env = dict(PATH='/usr/bin:/usr/sbin:/bin:/sbin', LC_ALL='C', HOME=str(home),
                   TMPDIR=str(home / 'tmp') + '/', NVMTL_PROCESS_ENV='1',
                   NVMTL_LOG_PATH=str(home / 'driver.log'), NVMTL_AIRCACHE=str(home / 'aircache'),
                   NVMTL_NO_FAILED_AIR='1', MESA_SHADER_CACHE_DIR=str(home / 'mesa'),
                   CLANG_MODULE_CACHE_PATH=str(home / 'clang'))
        if mode == 'change':
            env['NVMTL_NO_AIR_UNROLL'] = '1'
        if mode == 'lower':
            env['NVMTL_NO_ALIGN_GUARD'] = '1'
        if hashlib.sha256(driver.read_bytes()).hexdigest() != expected:
            raise SystemExit('Provider changed')
        subprocess.run([app, mode, driver, payload, *files], cwd=home,
                       timeout=60, check=True, env=env)
        check_translator(image, root, home / 'driver.log')
        if hashlib.sha256(driver.read_bytes()).hexdigest() != expected:
            raise ValueError('Provider changed during archive phase')

    phase('write', [])
    files, ok = fixtures(payload)
    original = payload.read_bytes()
    try:
        phase('read', files)
        if peer:
            phase('peer', [], other, second, alternate)
            writer, reader, rejected = [cache_tag(out / mode / 'driver.log')
                                        for mode in ('write', 'read', 'peer')]
            tree = plistlib.loads(original)
            if (tree.get('version') != 3 or tree.get('translator') != writer or writer != reader
                    or rejected == writer or payload.read_bytes() != original):
                raise ValueError('Translator separation or archive integrity check failed')
            print('PASS intact v3 archive, matched tags and distinct rejected peer', flush=True)
        if check_abi:
            phase('change', [])
            phase('lower', [])
            tags = [cache_tag(out / mode / 'driver.log') for mode in ('write', 'read', 'change', 'lower')]
            tree = plistlib.loads(payload.read_bytes())
            if tree['version'] != 3 or tree['translator'] != tags[0]:
                raise ValueError('Archive must identify the selected translator and modes')
            if tags[0] != tags[1] or tags[0] == tags[2] or tags[0] != tags[3]:
                raise ValueError('Expected one and only one translation mode change')
            print('PASS stable writer and reader tag, distinct translation and lowering modes rejected', flush=True)
    except subprocess.CalledProcessError as exc:
        if exc.returncode == 1:
            return 1
        raise
    return 0 if ok else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check-abi', action='store_true', help='require translation mode isolation')
    parser.add_argument('--provider', type=Path, required=True)
    parser.add_argument('--output', type=Path, help='new directory for retaining local evidence')
    parser.add_argument('--translator', type=Path, help='signed candidate libnvmtl_translate.dylib')
    parser.add_argument('--peer-translator', type=Path, help='second signed image for both archive directions')
    args = parser.parse_args()
    if args.peer_translator and not args.translator:
        parser.error('--peer-translator requires --translator')
    if args.output:
        args.output.mkdir(mode=0o700)
        return run(args.provider, args.output.resolve(), args.translator, args.check_abi, args.peer_translator)
    with tempfile.TemporaryDirectory(prefix='xe-archive-') as temp:
        return run(args.provider, Path(temp).resolve(), args.translator, args.check_abi, args.peer_translator)


if __name__ == '__main__':
    raise SystemExit(main())
