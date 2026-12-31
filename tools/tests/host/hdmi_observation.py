#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Redaction and failure boundaries. Only fake profiler and IORegistry inputs."""
import json
from pathlib import Path
import plistlib
import struct
import subprocess
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import hdmi_probe as probe
sys.path.pop(0)


class AudioPath(unittest.TestCase):
    def setUp(self):
        self.gpu = {'nmxgpu-claimed': True, 'class-code': bytes.fromhex('00000300'),
                    'vendor-id': 0x8086, 'hda-gfx': 'PRIVATE'}
        self.codec = {'IOHDACodecVendorID': 0x10ec0256, 'IOHDACodecAddress': 0}
        self.controller = {'IOClass': 'AppleHDAController', 'SimpleHDAControllerStarted': True,
                           'IORegistryEntryChildren': [self.codec]}
        self.pci = {'class-code': bytes.fromhex('00010400'), 'vendor-id': bytes.fromhex('86800000'),
                    'device-id': bytes.fromhex('c8510000'), 'hda-gfx': b'PRIVATE\x00',
                    'IORegistryEntryChildren': [{'IOClass': 'PRIVATE'}, self.controller]}

    def snapshot(self, hdef=None, gpu=None):
        calls = []

        def read(argv):
            self.assertEqual(argv[:5], ['/usr/sbin/ioreg', '-a', '-l', '-r', '-d'])
            calls.append(argv[5:])
            if argv[5:] == ['3', '-n', 'HDEF']:
                return plistlib.dumps([self.pci] if hdef is None else hdef)
            self.assertEqual(argv[5:], ['1', '-k', 'nmxgpu-claimed'])
            return plistlib.dumps([self.gpu] if gpu is None else gpu, fmt=plistlib.FMT_BINARY)

        result = probe.audio_path(read)
        self.assertEqual(len(calls), 2)
        self.assertNotIn('PRIVATE', json.dumps(result))
        return result

    def test_match_does_not_promote_the_analog_codec(self):
        self.assertEqual(self.snapshot(), dict(hdef_pci='8086:51c8', hda_gfx_text_match=True,
                         simplehda_controller_started=True, codec_addresses=[0],
                         intel_display_codec_addresses=[]))
        self.controller['IORegistryEntryChildren'].append(
            {'IOHDACodecVendorID': bytes.fromhex('1c288680'), 'IOHDACodecAddress': 2})
        self.assertEqual(self.snapshot()['intel_display_codec_addresses'], [2])
        self.pci['IORegistryEntryChildren'].append(
            {'IOHDACodecVendorID': 0x8086281c, 'IOHDACodecAddress': 4})
        self.assertEqual(self.snapshot()['codec_addresses'], [0, 2])

    def test_tokens_are_text_only_and_never_exported(self):
        for token in [b'PRIVATE\x00\x00', b'\x00', b'PRIVATE\x00NEXT', b'\xff', b'P'*200,
                      'PRIVATE\x00', 'P\n', 1, True]:
            self.gpu['hda-gfx'] = token
            self.assertIsNone(self.snapshot()['hda_gfx_text_match'])
        self.gpu['hda-gfx'] = 'other'
        self.assertFalse(self.snapshot()['hda_gfx_text_match'])
        del self.gpu['hda-gfx']
        self.assertIsNone(self.snapshot()['hda_gfx_text_match'])

    def test_ambiguous_or_invalid_controller_data(self):
        for multiple in [dict(gpu=[]), dict(hdef=[]), dict(hdef=[self.pci]*2), dict(gpu=[self.gpu]*2)]:
            with self.assertRaises(ValueError):
                self.snapshot(**multiple)
        for item, key, bad in [(self.gpu, 'nmxgpu-claimed', False), (self.pci, 'class-code', 0x030000),
                               (self.gpu, 'class-code', 0x040100), (self.pci, 'vendor-id', b'wrong'),
                               (self.controller, 'SimpleHDAControllerStarted', 'true'),
                               (self.codec, 'IOHDACodecAddress', 15),
                               (self.controller, 'IORegistryEntryChildren', [self.codec]*2),
                               (self.pci, 'IORegistryEntryChildren', [self.controller]*2)]:
            old = item[key]
            item[key] = bad
            with self.assertRaises(ValueError):
                self.snapshot()
            item[key] = old


class Evidence(unittest.TestCase):
    def setUp(self):
        self.display = {'_name': 'PRIVATE TV', '_spdisplays_display-serial-number2': 'PRIVATE NUMBER',
                        '_spdisplays_edid': 'PRIVATE EDID', 'spdisplays_connection_type': 'spdisplays_hdmi',
                        'spdisplays_resolution': '3840 x 2160 @ 60.00Hz', 'spdisplays_online': 'spdisplays_yes'}
        self.output = {'coreaudio_device_output': '2', 'coreaudio_device_srate': 48000,
                       'coreaudio_device_transport': 'coreaudio_device_type_hdmi', '_name': 'PRIVATE SPEAKERS'}
        self.profile = {'SPDisplaysDataType': [{'spdisplays_ndrvs': [self.display]}],
                        'SPAudioDataType': [{'_items': [self.output, {'coreaudio_device_input': 2}]}]}
        self.last = b''
        self.fb = {'XeFBHDMIRoute': struct.pack('<4I', 1, 1, 2, 594000), 'hda-gfx': b'PRIVATE'}
        self.sources = {'XeGfxIntelFramebuffer': [self.fb], 'IOHDACodecDevice': [
            {'IOHDACodecVendorID': 0x10ec0256, 'IOHDACodecAddress': 0},
            {'IOHDACodecVendorID': bytes.fromhex('1c288680'), 'IOHDACodecAddress': 2}]}

    def read(self, argv):
        if argv[0] == '/usr/sbin/system_profiler':
            return json.dumps(self.profile).encode()
        if argv[0] == '/usr/sbin/sysctl':
            self.assertEqual(argv, ['/usr/sbin/sysctl', '-in', 'debug.xefb_hdmi_last'])
            return self.last
        self.assertEqual(argv[:-1], ['/usr/sbin/ioreg', '-a', '-r', '-l', '-d', '1', '-c'])
        return plistlib.dumps(self.sources[argv[-1]])

    def snapshot(self):
        result = probe.collect(self.read)
        self.assertNotIn('PRIVATE', json.dumps(result))
        return result

    def test_audio_path_failure_is_local(self):
        def read(argv):
            if '-n' in argv and argv[-1] == 'HDEF':
                raise subprocess.TimeoutExpired('PRIVATE', 2)
            return self.read(argv)
        self.assertNotIn('audio_path', self.snapshot())
        info = probe.collect(read, include_audio_path=True)
        self.assertIsNone(info['audio_path'])
        self.assertEqual(info['errors'], ['audio_path'])
        self.assertEqual(info['intel_display_codec_addresses'], [2])
        self.assertNotIn('PRIVATE', json.dumps(info))

    def test_separate_observations(self):
        info = self.snapshot()
        self.assertEqual(info['errors'], [])
        self.assertEqual(info['displays'], [dict(connection='hdmi', online=True, width=3840, height=2160,
                                                 reported_hz=60.0)])
        self.assertEqual(info['audio_outputs'], [dict(transport='hdmi', channels=2, rate_hz=48000)])
        self.assertEqual(info['firmware_routes'], [dict(ddi='B', ddc=2, limit_khz=594000)])
        self.assertEqual(info['intel_display_codec_addresses'], [2])
        self.assertEqual(info['hda_codecs'], 2)
        self.assertNotIn('qualified', info)

    def test_last_probe_is_optional_and_historical(self):
        self.assertIsNone(self.snapshot()['last_hdmi_probe'])
        self.last = b'v1 3 prepared ok 2 4 600000 31 148500 dpll0\n'
        self.profile['SPDisplaysDataType'] = []
        self.profile['SPAudioDataType'] = []
        info = self.snapshot()
        self.assertEqual(info['last_hdmi_probe'], dict(
            sequence=3, state='prepared', ddc='ok', pin=2, blocks=4, sink_limit_khz=600000,
            rgb_1080p60=True, rgb_2160p30=True, rgb_2160p60=True, scdc=True, pcm48_stereo=True,
            planned_clock_khz=148500, candidate_pll=0))
        self.assertEqual(info['displays'], [])
        self.assertEqual(info['audio_outputs'], [])
        self.last = b'v1 4 lost removed 2 0 0 0 0 none'
        sample = self.snapshot()['last_hdmi_probe']
        self.assertEqual(sample['state'], 'lost')
        self.assertIsNone(sample['planned_clock_khz'])
        self.assertIsNone(sample['pcm48_stereo'])

    def mirror(self, first, second=None):
        samples = iter([first, first if second is None else second])
        calls = []

        def read(argv):
            if argv[-1] == 'debug.xefb_hdmi_status':
                self.assertEqual(argv, ['/usr/sbin/sysctl', '-in', 'debug.xefb_hdmi_status'])
                calls.append('status')
                return next(samples)
            if argv[-1] == 'debug.xefb_hdmi_last':
                calls.append('probe')
            return self.read(argv)

        info = probe.collect(read, include_mirror=True)
        self.assertNotIn('PRIVATE', json.dumps(info))
        self.assertNotIn('adlp_status', info)
        self.assertEqual(calls, ['status', 'probe', 'status'])
        return info

    def test_mirror_control_is_optional_and_passive(self):
        self.assertNotIn('mirror', self.snapshot())
        missing = self.mirror(b'')
        self.assertIsNone(missing['mirror'])
        self.assertEqual(missing['errors'], [])
        self.last = b'v1 0 none idle 0 0 0 0 0 none'
        for reason, level in [('firmware', 0), ('route', 0), ('level', 31), ('idle', 6)]:
            info = self.mirror(f'v1 off {reason} 0 0 0 {level}'.encode())
            self.assertEqual(info['mirror']['reason'], reason)
            self.assertEqual(info['mirror']['vbt_level'], level)
            self.assertEqual(info['mirror']['state'], 'off')
            self.assertNotIn('qualified', info)

    def test_synchronized_mirror_counts_are_not_link_evidence(self):
        self.last = b'v1 7 prepared ok 2 2 600000 31 148500 dpll0'
        info = self.mirror(b'v1 mirror running 7 11 1 1', b'v1 mirror running 7 12 2 1')
        self.assertEqual(info['errors'], [])
        self.assertEqual(info['mirror'], dict(state='mirror', reason='running', sequence=7,
                                              armed_frames=12, dropped_frames=2, vbt_level=1))
        for raw in (b'v1 bars running 7 0 0 0', b'v1 retained cleanup 7 12 0 6',
                    b'v1 off expired 7 0 0 0', b'v1 off no_frames 7 0 0 1',
                    b'v1 changing reserving 7 0 0 1', b'v1 off manual 7 13 0 6'):
            self.assertEqual(self.mirror(raw)['errors'], [])

    def test_reject_stale_or_unsafe_mirror_telemetry(self):
        self.last = b'v1 7 prepared ok 2 2 600000 31 148500 dpll1'
        good = b'v1 mirror running 7 11 1 1'
        for bad in (b'v1 off PRIVATE 7 0 0 1', b'v2 mirror running 7 1 0 1',
                    b'v1 mystery running 7 0 0 0', b'v1 mirror expired 7 0 0 0',
                    b'v1 bars running 7 1 0 0', b'v1 bars running 7 0 1 0',
                    b'v1 bars running 7 0 0 7', b'v1 off idle 7 0 0 32',
                    b'v1 off running 7 0 0 1', b'v1 mirror running 8 11 1 1',
                    b'v1 mirror running 7 4294967296 1 1', b'v1 mirror running 7 -1 1 1',
                    b'v1 off occupied 7 0 0 1 PRIVATE', b'\xff', b'x' * 145):
            info = self.mirror(bad)
            self.assertIn('mirror', info['errors'])
            self.assertIsNone(info['mirror'])
            self.assertEqual(info['last_hdmi_probe']['sequence'], 7)
        for second in (b'', b'v1 off manual 7 11 1 1', b'v1 mirror running 7 10 1 1',
                       b'v1 mirror running 7 11 0 1', b'v1 mirror running 7 11 1 2'):
            self.assertIn('mirror', self.mirror(good, second)['errors'])
        for last in (b'', b'v1 7 absent idle 2 0 0 0 0 none', b'PRIVATE'):
            self.last = last
            self.assertIn('mirror', self.mirror(good)['errors'])

    def test_reject_schema_drift_and_stale_plans(self):
        for self.last in (b'PRIVATE', b'v1 1 lost removed 2 4 600000 31 148500 dpll1',
                          b'v1 1 prepared ok 3 4 600000 31 148500 dpll1', b'v1 1 prepared ok 2 9 600000 31 148500 dpll1',
                          b'v1 1 prepared ok 2 4 600000 30 148500 dpll1', b'v1 1 prepared ok 2 2 600000 63 594000 dpll1',
                          b'v1 1 prepared ok 2 4 600000 31 148500 PRIVATE', b'v1 1 lost removed 2 0 0 0 0 dpll0',
                          b'v1 1 prepared ok 2 4 600000 31 148500 none', b'v1 1 PRIVATE ok 2 4 600000 31 148500 dpll1'):
            info = self.snapshot()
            self.assertIsNone(info['last_hdmi_probe'])
            self.assertEqual(info['errors'], ['probe'])
            self.assertEqual(info['intel_display_codec_addresses'], [2])

    def test_bluetooth_is_not_digital_display_audio(self):
        self.output['coreaudio_device_transport'] = 'coreaudio_device_type_bluetooth'
        self.assertEqual(self.snapshot()['audio_outputs'][0]['transport'], 'bluetooth')

    def test_no_inference(self):
        self.display['spdisplays_connection_type'] = 'spdisplays_displayport'
        self.display['spdisplays_resolution'] = '3840 x 2160'
        self.output['coreaudio_device_transport'] = 'coreaudio_device_type_displayport'
        self.sources['IOHDACodecDevice'].pop()
        info = self.snapshot()
        self.assertEqual(info['displays'][0]['connection'], 'displayport')
        self.assertIsNone(info['displays'][0]['reported_hz'])
        self.assertEqual(info['audio_outputs'][0]['transport'], 'displayport')
        self.assertEqual(info['intel_display_codec_addresses'], [])
        self.display['spdisplays_connection_type'] = 'spdisplays_usb_c'
        self.assertEqual(self.snapshot()['displays'][0]['connection'], 'usb-c')

    def test_unknown_fields_are_not_identifiers(self):
        self.display.update(spdisplays_connection_type='PRIVATE HDMI', spdisplays_resolution='PRIVATE',
                            spdisplays_online='PRIVATE')
        self.output.update(coreaudio_device_transport=['PRIVATE'], coreaudio_device_srate='PRIVATE')
        self.fb.pop('XeFBHDMIRoute')
        info = self.snapshot()
        self.assertEqual(info['firmware_routes'], [])
        self.assertEqual(info['displays'], [dict(connection='unknown', online=None, width=None, height=None,
                                                 reported_hz=None)])
        self.assertEqual(info['audio_outputs'], [dict(transport='unknown', channels=2, rate_hz=None)])

    def test_firmware_schema(self):
        for bad in (b'PRIVATE', 'PRIVATE', *[struct.pack('<4I', *v) for v in
                    [(2,1,1,594000), (1,0,1,594000), (1,1,4,0), (1,1,0,0), (1,1,3,599000)]]):
            self.fb['XeFBHDMIRoute'] = bad
            info = self.snapshot()
            self.assertIn('firmware', info['errors'])
            self.assertIsNone(info['firmware_routes'])

    def test_failure_is_not_an_empty_inventory(self):
        for data in (b'', b'PRIVATE', b'{}', b'[]', b'null', plistlib.dumps({'bad': 'PRIVATE'})):
            info = probe.collect(lambda cmd: data)
            self.assertNotIn('PRIVATE', json.dumps(info))
            self.assertIsNone(info['displays'])
            self.assertIsNone(info['audio_outputs'])
            self.assertIsNone(info['intel_display_codec_addresses'])
            self.assertIsNone(info['firmware_routes'])
            self.assertTrue(info['errors'])
        self.sources['IOHDACodecDevice'] = []
        self.assertEqual(self.snapshot()['intel_display_codec_addresses'], [])

    def test_one_failed_source_preserves_the_others(self):
        def timeout(argv):
            if argv[-1] == 'IOHDACodecDevice':
                raise subprocess.TimeoutExpired('PRIVATE', 10)
            return self.read(argv)
        info = probe.collect(timeout)
        self.assertEqual(info['errors'], ['codecs'])
        self.assertIsNone(info['hda_codecs'])
        self.assertEqual(info['displays'][0]['connection'], 'hdmi')
        self.assertEqual(info['firmware_routes'][0]['limit_khz'], 594000)


class Status(unittest.TestCase):
    def setUp(self):
        self.nodes = [{'vendor-id': bytes.fromhex('86800000'), 'subsystem-vendor-id': bytes.fromhex('25100000'),
                       'subsystem-id': bytes.fromhex('16160000'), 'nmxgpu-claimed': True,
                       'device-id': bytes.fromhex('ffff0000'), 'serial': 'PRIVATE'}]
        self.summary = {'debug.xefb_reg': b'debug.xefb_reg: read one display register: write its offset, read the value\n',
                        'debug.xegfx_stage': b'7', 'debug.xefb_power': b'0',
                        'debug.xefb_sleep_info': b'sleep forbidden | state 2 downs 0 ups 0',
                        'debug.xefb_visual': b'profile=reference device=46a3 display=13'}
        self.regs = {0x164280: 0x01e07801, 0x46010: 0, 0x46014: 0xcc000000, 0x46144: 0,
                     0x4438c: 0x1c000700, 0xc4004: 0x3f873f07, 0xc4008: 0, 0xc400c: 0,
                     0xc4030: 0xa8, 0xc4000: 0x30000}
        self.offsets = []

    def read(self, argv):
        if argv[0] == '/usr/sbin/ioreg':
            self.assertEqual(argv[1:], ['-a', '-r', '-d', '1', '-l', '-n', 'GFX0'])
            return plistlib.dumps(self.nodes)
        self.assertEqual(argv[:-1], ['/usr/sbin/sysctl', '-d' if argv[-1] == 'debug.xefb_reg' else '-n'])
        return self.summary[argv[-1]]

    def register(self, offset):
        self.offsets.append(offset)
        return self.regs[offset]

    def test_asserted_hpd_without_a_clock_is_not_a_display(self):
        status = probe.adlp_status(self.read, self.register)
        self.assertEqual(status, dict(hpd_b=True, detector_b=True, irq_b_pending=False, irq_b_unmasked=False,
                                      clock_b_gated=True, transcoder_b_clock=False, mbus_joined=False,
                                      panel_pll=1, powered_off_pll=0))
        self.assertEqual(set(self.offsets), set(self.regs))
        self.assertEqual(len(self.offsets), 2 * len(self.regs))
        self.assertNotIn('PRIVATE', json.dumps(status))
        self.regs.update({0x164280: 0x01e07800, 0x46010: 0xcc000054, 0xc4000: 0x10000})
        status = probe.adlp_status(self.read, self.register)
        self.assertFalse(status['hpd_b'])
        self.assertEqual(status['panel_pll'], 0)
        self.assertIsNone(status['powered_off_pll'])  # both in use

    def test_reject_driven_hpd_as_a_detector(self):
        self.regs[0xc4030] = 0xe8
        status = probe.adlp_status(self.read, self.register)
        self.assertTrue(status['hpd_b'])
        self.assertFalse(status['detector_b'])

    def test_status_is_opt_in_and_preserves_partial_inventory(self):
        def blocked(argv):
            raise subprocess.TimeoutExpired('PRIVATE', 2)
        info = probe.collect(blocked, register=self.register)
        self.assertNotIn('adlp_status', info)
        self.assertNotIn('adlp_status', info['errors'])
        info = probe.collect(blocked, include_status=True, register=self.register)
        self.assertIsNone(info['adlp_status'])
        self.assertIn('adlp_status', info['errors'])
        self.assertFalse(self.offsets)

    def test_no_register_reads_without_identity_and_power(self):
        for key in self.summary:
            old = self.summary[key]
            self.summary[key] = b'unknown'
            with self.assertRaises(ValueError):
                probe.adlp_status(self.read, self.register)
            self.summary[key] = old
        for key in ('vendor-id', 'subsystem-vendor-id', 'subsystem-id', 'nmxgpu-claimed'):
            old = self.nodes[0].pop(key)
            with self.assertRaises(ValueError):
                probe.adlp_status(self.read, self.register)
            self.nodes[0][key] = old
        self.nodes *= 2
        with self.assertRaises(ValueError):
            probe.adlp_status(self.read, self.register)
        self.assertFalse(self.offsets)

    def test_no_mixed_snapshots_or_unsafe_offsets(self):
        def change(offset):
            value = self.register(offset)
            if offset == 0xc4000:
                self.regs[offset] ^= 0x20000
            return value
        with self.assertRaises(ValueError):
            probe.adlp_status(self.read, change)
        self.regs[0xc4000] = 0xffffffff
        with self.assertRaises(ValueError):
            probe.adlp_status(self.read, self.register)
        self.assertNotIn(0xc5108, self.offsets)
        self.assertNotIn(0xc5108, probe.STATUS_OFFSETS.values())


if __name__ == '__main__':
    unittest.main()
