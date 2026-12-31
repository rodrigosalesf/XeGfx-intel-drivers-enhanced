#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Controls for the offscreen clients and the independent display clock."""
import json
import math
import os
from pathlib import Path
import pwd
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'gpu'))
import web_scene


class WebScene(unittest.TestCase):
    def test_pixels_and_renderer(self):
        renderer = 'ANGLE (Intel, ANGLE Metal Renderer: Intel Xe Graphics, Unspecified Version)'
        good = dict(frames=64, pixels=589824, badGL=0, badCopy=0, guards=2, renderer=renderer,
                    times=[2000]+[13]*63)
        self.assertEqual(web_scene.validate(good, 'chrome')['p95_ms'], 13)
        self.assertEqual(web_scene.validate(dict(good, renderer='Apple GPU'), 'webkit')['first_ms'], 2000)
        for name, value in [('frames', 63), ('pixels', 0), ('badGL', 1), ('badCopy', 2), ('guards', 0),
                            ('renderer', 'SwiftShader'), ('renderer', 'Apple GPU'), ('times', [0]*63),
                            ('renderer', 'Intel graphics without Metal'),
                            ('badGL', False), ('pixels', 589824.0), ('times', [math.nan]*64), ('times', [0]*64), ('times', [-1]*64)]:
            with self.subTest(field=name), self.assertRaises(ValueError):
                web_scene.validate(dict(good, **{name: value}), 'chrome')
        with self.assertRaises(ValueError):
            web_scene.validate(dict(good, renderer='software renderer'), 'webkit')

    def test_chrome_uses_a_test_keychain_and_its_own_profile(self):
        with tempfile.TemporaryDirectory() as name:
            tmp = Path(name)
            args, env = web_scene.chrome_client(Path('/fixture/Chrome'), tmp)
            self.assertEqual(env['HOME'], pwd.getpwuid(os.getuid()).pw_dir)
            self.assertNotIn('DYLD_INSERT_LIBRARIES', env)
            self.assertNotIn('CHROME_USER_DATA_DIR', env)
            self.assertNotIn('TMPDIR', env)
            for flag in ['--use-mock-keychain', '--no-first-run', '--disable-extensions',
                         '--disable-sync', '--disable-background-networking']:
                self.assertIn(flag, args)
            self.assertFalse(any(str(arg).startswith(('--no-sandbox', '--disable-gpu',
                                                      '--remote-debugging-port')) for arg in args))
            self.assertEqual([a for a in args if str(a).startswith('--user-data-dir=')],
                             ['--user-data-dir=' + str(tmp / 'profile')])
            self.assertEqual(args[-1], (web_scene.HERE / 'probe.html').as_uri())
            self.assertIn('--screenshot=' + str(tmp / 'surface.png'), args)
            self.assertIn('--window-size=128,72', args)
            self.assertIn('--force-device-scale-factor=1', args)
            self.assertIn('--dump-dom', args)
            self.assertNotIn('--remote-debugging-pipe', args)
            self.assertFalse((tmp / 'profile').exists())
            (tmp / 'profile').mkdir()
            with self.assertRaises(ValueError):
                web_scene.chrome_client(Path('/fixture/Chrome'), tmp)

    def test_missing_and_stale_compositor_evidence(self):
        with tempfile.TemporaryDirectory() as name:
            tmp = Path(name)
            with self.assertRaises(ValueError):
                web_scene.check_surface(tmp, tmp)
            (tmp / 'surface.png').symlink_to(Path(__file__).resolve())
            with self.assertRaises(ValueError):
                web_scene.check_surface(tmp, tmp)

    def test_shutdown_is_checked_even_after_a_valid_dom(self):
        # The browser can return the entire DOM and then fail on shutdown.
        msg = 'CVDisplayLinkCreateWithCGDisplay failed. CVReturn: -6670\n'
        for rc, problem in [(2, 'Teardown watchdog expired'), (0, 'Invalid mailbox.'),
                            (0, 'SharedImageManager::ProduceOverlay:'), (2, ''),
                            (0, 'GPU process exited unexpectedly'), (0, 'Teardown watchdog expired'),
                            (0, '[1:ERROR:gpu/vulkan/device.cc:1] test error')]:
            with self.subTest(rc=rc, issue=problem), tempfile.TemporaryDirectory() as name:
                out = Path(name)
                with self.assertRaises(RuntimeError):
                    web_scene.check_client(out, rc, msg + problem + '\nprivate test path\n', engine='chrome')
                text = (out / 'client.json').read_text()
                self.assertNotIn('private test path', text)
                self.assertEqual(json.loads(text)['exit'], rc)
        with tempfile.TemporaryDirectory() as name:
            report = web_scene.check_client(Path(name), 0, msg*8, engine='chrome')
            self.assertEqual(report['display_link_errors'], [-6670]*8)

    def test_display_warning_is_specific_to_headless_chrome(self):
        for engine, code in [('chrome', -6660), ('webkit', -6670), ('display', -6670)]:
            with self.subTest(engine=engine), tempfile.TemporaryDirectory() as tmp:
                message = f'CVDisplayLinkCreateWithCGDisplay failed. CVReturn: {code}'
                with self.assertRaises(RuntimeError):
                    web_scene.check_client(Path(tmp), 0, message, engine=engine)

    def test_dom(self):
        good = '<!doctype html><pre id="result">{&quot;frames&quot;:64}</pre>'
        self.assertEqual(web_scene.parse_scene(good, 'chrome'), dict(frames=64))
        self.assertEqual(web_scene.parse_scene('{"frames":64}', 'webkit'), dict(frames=64))
        for bad in ['', good*2, '<pre id="result">[]</pre>', '<pre id="result">oops</pre>']:
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                web_scene.parse_scene(bad, 'chrome')

    def test_link(self):
        header = 'main 1920x1080 internal=1 nominal=60.000000'
        rows = [f'{i} 16.600000 16.666667 16.666667' for i in range(1, 241)]
        def check(lines):
            return web_scene.display('\n'.join([header]+lines))
        for invalid in ['main 0x1080 internal=1 nominal=60', 'main 1920x1080 internal=1 nominal=0']:
            with self.assertRaises(ValueError):
                web_scene.display('\n'.join([invalid]+rows))
        self.assertEqual(check(rows)['long_callbacks'], 0)
        self.assertEqual(check(['1 35 33.333333 33.333333']+rows[1:])['long_callbacks'], 1)
        for lines in [rows[:3], rows[1:]+[rows[-1]], ['1 0 16 16']+rows[1:],
                      ['1 nan 16 16']+rows[1:], ['1 16 0 16']+rows[1:]]:
            with self.assertRaises(ValueError):
                check(lines)


if __name__ == '__main__':
    unittest.main()
