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
            'usb': 'usb', 'thunderbolt': 'thunderbolt', 'bluetooth': 'bluetooth'}.get(value[len(prefix):], 'unknown')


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


def _pci_field(node, key):
    value = node.get(key)
    if isinstance(value, bytes) and len(value) == 4:
        value = int.from_bytes(value, 'little')
    if type(value) is not int or not 0 < value < 0xffffffff:
        raise ValueError('invalid PCI value')
    return value


def _route_text(node):
    # Compare only printable ASCII. Apple-style OSData can include one
    # trailing NUL. Never export the token or treat it as codec ownership.
    value = node.get('hda-gfx')
    if isinstance(value, bytes) and 0 < len(value) <= 65:
        if value.endswith(b'\0'):
            value = value[:-1]
        if not value.isascii():
            return None
        value = value.decode('ascii')
    if isinstance(value, str) and re.fullmatch('[ -~]{1,64}', value):
        return value
    return None


def audio_path(read):
    """Compare the claimed Intel GPU with the HDEF controller's immediate codec children."""
    hdef = rows(plistlib.loads(read(['/usr/sbin/ioreg', '-a', '-l', '-r', '-d', '3', '-n', 'HDEF'])))
    gpu = rows(plistlib.loads(read(['/usr/sbin/ioreg', '-a', '-l', '-r', '-d', '1', '-k', 'nmxgpu-claimed'])))
    if len(hdef) != 1 or len(gpu) != 1:
        raise ValueError('ambiguous HDEF or GPU')
    audio, video = hdef[0], gpu[0]
    device = _pci_field(audio, 'device-id')
    if (video.get('nmxgpu-claimed') is not True or _pci_field(video, 'vendor-id') != 0x8086
            or _pci_field(video, 'class-code') >> 16 != 3 or _pci_field(audio, 'vendor-id') != 0x8086
            or _pci_field(audio, 'class-code') >> 8 not in (0x0401, 0x0403) or device >= 0xffff):
        raise ValueError('unexpected controller')
    controllers = [node for node in rows(audio.get('IORegistryEntryChildren'))
                   if node.get('IOClass') == 'AppleHDAController']
    if len(controllers) != 1:
        raise ValueError('missing or ambiguous HDA controller')
    controller = controllers[0]
    started = controller.get('SimpleHDAControllerStarted')
    if started is not None and type(started) is not bool:
        raise ValueError('invalid controller flag')
    children = [x for x in rows(controller.get('IORegistryEntryChildren', []))
                if 'IOHDACodecVendorID' in x or 'IOHDACodecAddress' in x]
    addresses = [number(x.get('IOHDACodecAddress'), 14) for x in children]
    if None in addresses or len(set(addresses)) != len(addresses):
        raise ValueError('invalid or duplicate codec address')
    _, displays = codecs(children)
    a, v = _route_text(audio), _route_text(video)
    return dict(hdef_pci=f'8086:{device:04x}', hda_gfx_text_match=(a == v if a and v else None),
                simplehda_controller_started=started, codec_addresses=sorted(addresses),
                intel_display_codec_addresses=displays)


def last_probe(data):
    """Decode the last manual sample. Never issue the write that requests one."""
    if not data:
        return None  # sysctl -i and a driver with no experimental controls
    if len(data) > 128:
        raise ValueError('oversize probe')
    version, seq, state, ddc, pin, count, limit, flags, clock, pll = data.decode('ascii').split()
    seq, pin, count, limit, flags, clock = (number(field, bound) for field, bound in (
        (seq, 0xffffffff), (pin, 2), (count, 8), (limit, 600000), (flags, 31), (clock, 148500)))
    if version != 'v1' or None in (seq, pin, count, limit, flags, clock):
        raise ValueError('invalid probe format')
    idle = ('none', 'route', 'unavailable')
    states = idle + ('unsafe', 'absent', 'lost', 'transfer', 'too_large',
                     'malformed', 'changed', 'unsupported', 'clock', 'buffer', 'rejected', 'prepared')
    if (state not in states or ddc not in ('idle', 'ok', 'removed', 'busy', 'nak', 'timeout', 'invalid')
            or pin != (0 if state in idle else 2) or (seq == 0) != (state == 'none')
            or (state in idle + ('unsafe', 'absent') and ddc != 'idle')):
        raise ValueError('invalid probe state')
    prepared = state == 'prepared'
    if prepared:
        if (ddc != 'ok' or count < 2 or limit < 148500 or clock != 148500
                or not (flags & 1) or pll not in ('dpll0', 'dpll1')):
            raise ValueError('invalid 1080p60 plan')
    elif any((count, limit, flags, clock)) or pll != 'none':
        raise ValueError('stale probe data')
    result = dict(sequence=seq, state=state, ddc=ddc, pin=pin or None, blocks=count,
                  sink_limit_khz=limit or None, planned_clock_khz=clock or None,
                  candidate_pll=int(pll[-1]) if prepared else None)
    for bit, key in enumerate(('rgb_1080p60', 'rgb_2160p30', 'rgb_2160p60', 'scdc', 'pcm48_stereo')):
        result[key] = bool(flags & (1 << bit)) if prepared else None
    return result


def mirror_status(data):
    """Versioned software counters. They never establish that the sink displayed a frame."""
    if not data:
        return None
    if len(data) > 144:
        raise ValueError('oversize mirror status')
    version, state, reason, seq, armed, drops, level = data.decode('ascii').split()
    seq, armed, drops, level = (number(field, bound) for field, bound in (
        (seq, 0xffffffff), (armed, 0xffffffff), (drops, 0xffffffff), (level, 31)))
    reasons = ('idle', 'firmware', 'route', 'level', 'reserving', 'occupied', 'allocation', 'unavailable',
               'unsafe', 'absent', 'lost', 'transfer', 'too_large', 'malformed', 'changed', 'unsupported',
               'clock', 'buffer', 'rejected', 'memory', 'busy', 'power', 'pll', 'mux', 'ddi', 'phy',
               'timing', 'dbuf', 'colour', 'packets', 'link', 'pipe', 'plane', 'running', 'expired',
               'no_frames', 'stalled', 'transition', 'wsaa', 'manual', 'cleanup', 'unmap')
    if (version != 'v1' or state not in ('off', 'changing', 'retained', 'bars', 'mirror')
            or reason not in reasons or None in (seq, armed, drops, level)):
        raise ValueError('invalid mirror status')
    active = state in ('bars', 'mirror')
    if (active != (reason == 'running') or (active and (not seq or level > 6))
            or (state == 'bars' and (armed or drops))):
        raise ValueError('inconsistent mirror state')
    return dict(state=state, reason=reason, sequence=seq, armed_frames=armed,
                dropped_frames=drops, vbt_level=level)


def checked_mirror(before, after, probe):
    """Bracket the last DDC result. Reject a transition, a reset or a different transaction."""
    a, b = mirror_status(before), mirror_status(after)
    if a is None and b is None:
        return None
    if (not a or not b or not probe or b['sequence'] != probe['sequence']
            or any(a[k] != b[k] for k in ('state', 'reason', 'sequence', 'vbt_level'))
            or any(a[k] > b[k] for k in ('armed_frames', 'dropped_frames'))
            or (b['state'] in ('bars', 'mirror') and probe['state'] != 'prepared')):
        raise ValueError('stale mirror status')
    return b


# The older driver's diagnostic takes a register offset as input and returns
# its value in the same call. Keep this optional and limited to south-display
# status and always-on clock selectors. No GMBUS2 (read-to-acquire), payload,
# power, interrupt, pin, PLL, pointer or output configuration writes.
STATUS_OFFSETS = {
    'mux': 0x164280, 'pll0': 0x46010, 'pll1': 0x46014, 'clock_b': 0x46144,
    'mbus': 0x4438c, 'mask': 0xc4004, 'pending': 0xc4008, 'enabled': 0xc400c,
    'hotplug': 0xc4030, 'live': 0xc4000,
}


def _status_register(offset):
    import ctypes as c
    import sys

    if sys.platform != 'darwin' or offset not in STATUS_OFFSETS.values():
        raise ValueError('unsupported display diagnostic')
    query = c.CDLL(None, use_errno=True).sysctlbyname
    query.argtypes = [c.c_char_p, c.c_void_p, c.POINTER(c.c_size_t), c.c_void_p, c.c_size_t]
    query.restype = c.c_int
    result, size, selector = c.c_uint32(), c.c_size_t(4), c.c_uint32(offset)
    if query(b'debug.xefb_reg', c.byref(result), c.byref(size), c.byref(selector), 4) or size.value != 4:
        raise OSError(c.get_errno(), 'display diagnostic unavailable')
    return result.value


def adlp_status(read, register):
    def query(name, option='-n'):
        return read(['/usr/sbin/sysctl', option, 'debug.' + name]).decode('ascii').strip()

    def awake():
        return (query('xegfx_stage') == '7' and query('xefb_power') == '0'
                and 'state 2 downs' in query('xefb_sleep_info')
                and re.search(r'\bdevice=46a3 display=13\b', query('xefb_visual')))

    devices = rows(plistlib.loads(read(['/usr/sbin/ioreg', '-a', '-r', '-d', '1', '-l', '-n', 'GFX0'])))
    expected = {'vendor-id': 0x8086, 'subsystem-vendor-id': 0x1025, 'subsystem-id': 0x1616}
    if (len(devices) != 1 or devices[0].get('nmxgpu-claimed') is not True
            or any(devices[0].get(key) != struct.pack('<I', value) for key, value in expected.items())
            or query('xefb_reg', '-d') != 'debug.xefb_reg: read one display register: write its offset, read the value'
            or not awake()):
        raise ValueError('ineligible hardware or driver')
    # A high HPD level is not proof of a usable port. Refuse to merge
    # samples from different clock assignments or hotplug transitions.
    def sample():
        return {key: register(offset) for key, offset in STATUS_OFFSETS.items()}

    regs = sample()
    if (any(type(v) is not int or not 0 <= v <= (0xffffffff if k == 'mask' else 0xfffffffe)
                for k, v in regs.items())
            or not awake() or regs != sample() or not awake()):
        raise ValueError('unreadable or unstable display status')
    mux = regs['mux']
    panel = mux & 3
    both = 0xcc000000
    known = panel < 2 and not (mux & 0x400) and regs['pll' + str(panel)] & both == both
    spare = 1 - panel if known and not regs['pll' + str(1 - panel)] & both else None
    return dict(hpd_b=bool(regs['live'] & 0x20000), detector_b=(regs['hotplug'] & 0xc0) == 0x80,
                irq_b_pending=bool(regs['pending'] & 0x20000),
                irq_b_unmasked=bool(regs['enabled'] & ~regs['mask'] & 0x20000),
                clock_b_gated=bool(mux & 0x800), transcoder_b_clock=bool(regs['clock_b'] & 0xf0000000),
                mbus_joined=bool(regs['mbus'] & 0x80000000),
                panel_pll=panel if known else None, powered_off_pll=spare)


def collect(read=capture, *, include_status=False, include_mirror=False,
            include_audio_path=False, register=_status_register):
    # Missing or failed inputs are null, while [] means a successful empty observation.
    errors = []
    result = dict(schema=1, errors=errors, displays=None, audio_outputs=None, firmware_routes=None,
                  last_hdmi_probe=None,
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
    status_command = ['/usr/sbin/sysctl', '-in', 'debug.xefb_hdmi_status']
    if include_mirror:
        result['mirror'] = None
        try:
            before = read(status_command)
        except failures:
            before = None
    try:
        result['last_hdmi_probe'] = last_probe(read(['/usr/sbin/sysctl', '-in', 'debug.xefb_hdmi_last']))
    except failures:
        errors.append('probe')
    if include_mirror:
        try:
            after = read(status_command)
            if before is None:
                raise ValueError('missing first mirror sample')
            result['mirror'] = checked_mirror(before, after, result['last_hdmi_probe'])
        except failures:
            errors.append('mirror')
    try:
        result['hda_codecs'], result['intel_display_codec_addresses'] = codecs(registry('IOHDACodecDevice'))
    except failures:
        errors.append('codecs')
    if include_audio_path:
        try:
            result['audio_path'] = audio_path(read)
        except failures:
            result['audio_path'] = None
            errors.append('audio_path')
    if include_status:
        try:
            result['adlp_status'] = adlp_status(read, register)
        except failures:
            result['adlp_status'] = None
            errors.append('adlp_status')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--adlp-status', action='store_true',
                        help='On a qualified 46A3, select fixed read-only status offsets through debug.xefb_reg. '
                             'Leaves its diagnostic selector on SDEISR. No EDID request or hardware write.')
    parser.add_argument('--mirror-status', action='store_true',
                        help='Read the manual DDI B state and counters around the last probe. '
                             'Does not probe DDC, start transmission or read display registers.')
    parser.add_argument('--audio-path', action='store_true',
                        help='Inspect only HDEF controller children and the GPU text match. No HDA verbs.')
    args = parser.parse_args()
    info = collect(include_status=args.adlp_status, include_mirror=args.mirror_status,
                   include_audio_path=args.audio_path)
    print(json.dumps(info, sort_keys=True, indent=2))
    raise SystemExit(1 if info['errors'] else 0)
