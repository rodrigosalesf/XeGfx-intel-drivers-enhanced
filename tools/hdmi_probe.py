#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Read-only macOS display and audio inventory. No link or PCM qualification.

Keep the observations separate. Neither a firmware route nor a codec ID
proves that an external monitor, a live stream or a converter is present.
See licenses/XeGfx-HDMI-references.txt for prior work.
"""
import argparse
import json
import plistlib
import re
import struct
import subprocess
from xml.parsers.expat import ExpatError


def capture(argv):
    return subprocess.run(argv, check=True, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                          timeout=30).stdout


def rows(value):
    if not isinstance(value, list) or not all(isinstance(item, dict) for item in value):
        raise ValueError('unexpected inventory')
    return value


def number(value, limit):
    if isinstance(value, str) and re.fullmatch(r'[0-9]{1,10}', value):
        value = int(value)
    return value if type(value) is int and 0 <= value <= limit else None


def transport(value, prefix):
    if not isinstance(value, str) or not value.startswith(prefix):
        return 'unknown'
    return {'builtin': 'builtin', 'internal': 'internal', 'hdmi': 'hdmi', 'displayport': 'displayport',
            'display_port': 'displayport', 'usb_c': 'usb-c', 'usbc': 'usb-c',
            'usb': 'usb', 'thunderbolt': 'thunderbolt'}.get(value[len(prefix):], 'unknown')


def display(item):
    width = height = hz = None
    for field in ('spdisplays_resolution', '_spdisplays_resolution', '_spdisplays_pixels'):
        value = item.get(field)
        match = isinstance(value, str) and re.fullmatch(
            r'(\d{2,5})\s*[x×]\s*(\d{2,5})(?:\s*@\s*(\d{1,3}(?:[.,]\d{1,3})?)\s*Hz)?', value)
        if match:
            width, height = int(match[1]), int(match[2])
            if match[3]:
                hz = float(match[3].replace(',', '.'))
            break
    state = item.get('spdisplays_online')
    online = True if state == 'spdisplays_yes' else False if state == 'spdisplays_no' else None
    return dict(connection=transport(item.get('spdisplays_connection_type'), 'spdisplays_'),
                online=online, width=width, height=height, reported_hz=hz)


def outputs(profile):
    result = []
    for group in rows(profile['SPAudioDataType']):
        for audio in rows(group['_items']):
            if 'coreaudio_device_output' not in audio:
                continue
            channels = number(audio['coreaudio_device_output'], 256)
            if channels is None:
                raise ValueError('unexpected output channel count')
            if channels:
                result.append(dict(transport=transport(audio.get('coreaudio_device_transport'),
                                                       'coreaudio_device_type_'),
                                   channels=channels, rate_hz=number(audio.get('coreaudio_device_srate'), 768000)))
    return result


def firmware(devices):
    result = []
    for device in devices:
        if 'XeFBHDMIRoute' not in device:
            continue
        data = device['XeFBHDMIRoute']
        if not isinstance(data, bytes) or len(data) != 16:
            raise ValueError('unexpected route size')
        version, ddi, pin, limit = struct.unpack('<4I', data)
        if version != 1 or ddi != 1 or pin not in (1, 2, 3) or limit not in (
                0, 165000, 297000, 300000, 340000, 594000):
            raise ValueError('unexpected firmware route')
        result.append(dict(ddi='B', ddc=pin, limit_khz=limit))
    return result


def codecs(devices):
    addresses = []
    for device in devices:
        code = device['IOHDACodecVendorID']
        if isinstance(code, bytes) and len(code) == 4:
            code = int.from_bytes(code, 'little')
        code = number(code, 0xffffffff)
        if code in (None, 0, 0xffffffff):
            raise ValueError('unexpected codec ID')
        if code >> 8 == 0x808628 and (code & 255):
            address = number(device.get('IOHDACodecAddress'), 14)
            if address is None:
                raise ValueError('unexpected codec address')
            addresses.append(address)
    return len(devices), sorted(addresses)


def collect(read=capture):
    # Missing or failed inputs are null, while [] means a successful empty observation.
    errors = []
    result = dict(schema=1, errors=errors, displays=None, audio_outputs=None, firmware_routes=None,
                  hda_codecs=None, intel_display_codec_addresses=None)
    failures = (OSError, subprocess.SubprocessError, ValueError, KeyError, TypeError,
                ExpatError, plistlib.InvalidFileException)

    def registry(name):
        return rows(plistlib.loads(read(['/usr/sbin/ioreg', '-a', '-r', '-l', '-d', '1', '-c', name])))

    try:
        profile = json.loads(read(['/usr/sbin/system_profiler', 'SPDisplaysDataType', 'SPAudioDataType', '-json']))
    except failures:
        errors.append('profiler')
    else:
        try:
            result['displays'] = [display(d) for card in rows(profile['SPDisplaysDataType'])
                                  for d in rows(card.get('spdisplays_ndrvs', []))]
        except failures:
            errors.append('displays')
        try:
            result['audio_outputs'] = outputs(profile)
        except failures:
            errors.append('audio')
    try:
        result['firmware_routes'] = firmware(registry('XeGfxIntelFramebuffer'))
    except failures:
        errors.append('firmware')
    try:
        result['hda_codecs'], result['intel_display_codec_addresses'] = codecs(registry('IOHDACodecDevice'))
    except failures:
        errors.append('codecs')
    return result


if __name__ == '__main__':
    argparse.ArgumentParser(description=__doc__).parse_args()
    info = collect()
    print(json.dumps(info, sort_keys=True, indent=2))
    raise SystemExit(1 if info['errors'] else 0)
