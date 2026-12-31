# SPDX-License-Identifier: BSD-2-Clause
"""Verify staged or installed XeGfx images and attest the translator loaded by each client."""
import hashlib
from pathlib import Path
import re
import shutil
import subprocess

LIBRARY = 'libnvmtl_translate.dylib'
BUNDLES = Path('/Library/GPUBundles')
INSTALLED_DRIVER = BUNDLES / 'NVMTLDriverXe.bundle/Contents/MacOS/NVMTLDriverXe'
INSTALLED_LIB = BUNDLES / 'nvmtl-xe' / LIBRARY


def translator_target(source, provider, folder):
    # A bundle signature covers its Info.plist. Keep the deployed pair intact
    # and never put a candidate beside a plugin outside the private test dir.
    if provider == INSTALLED_DRIVER and source == INSTALLED_LIB:
        return INSTALLED_LIB
    if provider.parent != folder:
        raise ValueError('Use the installed pair or a standalone plugin with a candidate translator')
    return folder / LIBRARY


def stage_translator(source, provider, folder):
    if not source:
        return None
    source = source.resolve(strict=True)
    staged = translator_target(source, provider, folder)
    installed = staged == INSTALLED_LIB
    if installed:
        subprocess.run(['/usr/bin/codesign', '--verify', '--deep', '--strict', provider.parents[2]],
                       timeout=30, check=True)
    else:
        if staged.exists() or staged.is_symlink():
            raise ValueError('Unexpected image next to the provider')
        shutil.copyfile(source, staged)
        staged.chmod(0o700)
    subprocess.run(['/usr/bin/codesign', '--verify', '--strict', staged], timeout=30, check=True)
    if subprocess.check_output(['/usr/bin/lipo', '-archs', staged], timeout=30).strip() != b'x86_64':
        raise ValueError('Unexpected translator architecture')
    uuid = subprocess.check_output(['/usr/bin/xcrun', 'dwarfdump', '-u', staged],
                                   timeout=30, text=True).split()[1].upper()
    if not re.fullmatch('[0-9A-F-]{36}', uuid) or staged.read_bytes() != source.read_bytes():
        raise ValueError('Invalid translator UUID or copy')
    digest = hashlib.sha256(staged.read_bytes()).hexdigest()
    print('translator', uuid, 'sha256', digest, flush=True)
    return {'uuid': uuid, 'sha256': digest, 'installed': installed}


def check_translator(identity, folder, log):
    if not identity:
        return
    staged = INSTALLED_LIB if identity.get('installed') else folder / LIBRARY
    if hashlib.sha256(staged.read_bytes()).hexdigest() != identity['sha256']:
        raise ValueError('Translator changed while running')
    # nvmtl_image_ident obtains the module of the resolved nvmtl_translate symbol.
    opened = [line.split('translate: opened ', 1)[1].split(' (cache tag ', 1)[0]
              for line in Path(log).read_text(errors='replace').splitlines()
              if 'translate: opened ' in line]
    expected = identity['uuid'] + ' ' + str(staged)
    if opened != [expected]:
        raise ValueError(f'No proof of the requested translator in {log.name}')
