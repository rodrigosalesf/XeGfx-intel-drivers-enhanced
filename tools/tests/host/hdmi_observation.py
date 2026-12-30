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


class Evidence(unittest.TestCase):
    def setUp(self):
        self.display = {'_name': 'PRIVATE TV', '_spdisplays_display-serial-number2': 'PRIVATE NUMBER',
                        '_spdisplays_edid': 'PRIVATE EDID', 'spdisplays_connection_type': 'spdisplays_hdmi',
                        'spdisplays_resolution': '3840 x 2160 @ 60.00Hz', 'spdisplays_online': 'spdisplays_yes'}
        self.output = {'coreaudio_device_output': '2', 'coreaudio_device_srate': 48000,
                       'coreaudio_device_transport': 'coreaudio_device_type_hdmi', '_name': 'PRIVATE SPEAKERS'}
        self.profile = {'SPDisplaysDataType': [{'spdisplays_ndrvs': [self.display]}],
                        'SPAudioDataType': [{'_items': [self.output, {'coreaudio_device_input': 2}]}]}
        self.fb = {'XeFBHDMIRoute': struct.pack('<4I', 1, 1, 2, 594000), 'hda-gfx': b'PRIVATE'}
        self.sources = {'XeGfxIntelFramebuffer': [self.fb], 'IOHDACodecDevice': [
            {'IOHDACodecVendorID': 0x10ec0256, 'IOHDACodecAddress': 0},
            {'IOHDACodecVendorID': bytes.fromhex('1c288680'), 'IOHDACodecAddress': 2}]}

    def read(self, argv):
        if argv[0] == '/usr/sbin/system_profiler':
            return json.dumps(self.profile).encode()
        self.assertEqual(argv[:-1], ['/usr/sbin/ioreg', '-a', '-r', '-l', '-d', '1', '-c'])
        return plistlib.dumps(self.sources[argv[-1]])

    def snapshot(self):
        result = probe.collect(self.read)
        self.assertNotIn('PRIVATE', json.dumps(result))
        return result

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


if __name__ == '__main__':
    unittest.main()
