#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise the public runner CLI and the process supervisor with deliberate failures."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

TOOLS = Path(__file__).resolve().parents[2]
RUNNER = TOOLS / 'test.py'


class Contracts(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.out = self.root / 'new output'

    def cli(self, *args, code=0):
        proc = subprocess.run([sys.executable, '-IB', RUNNER, *args], text=True,
                              cwd=self.root, capture_output=True, timeout=60)
        self.assertEqual(proc.returncode, code, proc.stdout + proc.stderr)
        return proc.stdout

    def test_inventory(self):
        result = json.loads(self.cli('--list', '--only', 'gpu_*', '--output', self.out))
        self.assertFalse(self.out.exists())
        jobs = result['jobs']
        self.assertEqual(len(jobs), len({job['name'] for job in jobs}))
        expect = {p.stem[5:] for p in (TOOLS / 'tests').glob('test_*.sh')}
        self.assertEqual(expect, {j['name'] for j in jobs if j['kind'] == 'shell'})
        self.assertIn('gc6_guard', result['excluded'])
        for job in jobs:
            self.assertEqual(job['selected'], job['name'].startswith('gpu_'))
            if job['selected']:
                self.assertIn('gpu', job['missing'])
        by_name = {j['name']: j for j in jobs}
        self.assertIn('provider', by_name['gpu_vfe']['missing'])
        self.assertIn('translator', by_name['gpu_archive']['missing'])
        self.assertEqual(set(by_name['gpu_archive_cross']['missing']),
                         {'gpu', 'provider', 'translator', 'peer_translator'})
        self.assertIn('runner_contract', by_name)
        self.assertEqual(set(by_name['gpu_chrome']['missing']), {'gpu', 'chrome'})
        self.assertEqual(by_name['gpu_webkit']['missing'], ['gpu'])
        self.assertEqual(by_name['gpu_display']['missing'], ['gpu'])
        self.assertEqual(set(by_name['gpu_player']['missing']), {'gpu', 'video_bin'})
        self.assertEqual(set(by_name['gpu_callback']['missing']), {'gpu', 'translator', 'vk_include'})
        self.assertEqual(by_name['xifb_hdmi_probe']['kind'], 'cpu')
        self.assertIn('xg_pm_gates', by_name)

    def test_archive_pair(self):
        sys.path.insert(0, str(TOOLS / 'tests/gpu'))
        self.addCleanup(sys.path.pop, 0)
        from archive import validate_pair
        a = dict(uuid='a', sha256='first')
        b = dict(uuid='b', sha256='second')
        validate_pair(a, b)
        for other in (None, a, dict(b, uuid='a'), dict(b, sha256='first')):
            with self.assertRaises(ValueError):
                validate_pair(a, other)

    def test_installed_pair_and_translator_evidence(self):
        from hashlib import sha256
        from unittest.mock import patch
        sys.path.insert(0, str(TOOLS / 'tests/gpu'))
        self.addCleanup(sys.path.pop, 0)
        import xe_images as images
        plugin = self.root / 'NVMTLDriverXe'
        lib = self.root / images.LIBRARY
        lib.write_bytes(b'installed')
        plugin.touch()
        self.out.mkdir()
        staged = self.out / images.LIBRARY
        self.assertEqual(images.translator_target(lib, self.out / plugin.name, self.out), staged)
        with patch.object(images, 'INSTALLED_DRIVER', plugin), patch.object(images, 'INSTALLED_LIB', lib):
            self.assertEqual(images.translator_target(lib, plugin, self.out), lib)
            for src, provider in [(staged, plugin), (lib, self.root / 'other')]:
                with self.assertRaises(ValueError):
                    images.translator_target(src, provider, self.out)
            ident = dict(uuid='12345678-1234-1234-1234-123456789ABC',
                         sha256=sha256(lib.read_bytes()).hexdigest(), installed=True)
            log = self.root / 'driver.log'
            line = "translate: opened {} {} (cache tag uuid-abc)\n".format(ident['uuid'], lib)
            log.write_text(line)
            images.check_translator(ident, self.out, log)
            for bad in ('', line * 2, line.replace(str(lib), str(staged)), line.replace('1234', '5678')):
                log.write_text(bad)
                with self.assertRaises(ValueError):
                    images.check_translator(ident, self.out, log)
            log.write_text(line)
            lib.write_bytes(b'changed')
            with self.assertRaises(ValueError):
                images.check_translator(ident, self.out, log)

    def test_coreimage_handoff(self):
        sys.path.insert(0, str(TOOLS / 'tests/gpu'))
        self.addCleanup(sys.path.pop, 0)
        from coreimage import evidence
        log = 'pair 67 89\n' + ''.join(
            f'frame={i} wrong=0 views=0 padding=0 control={int(i==8)}\n' for i in range(9))
        log += ('PASS single producer\nCore Image frames=8 pixels=245760 padding=65536 intentional=1\n'
                'PASS single system consumer\n')
        direct = ''.join(f"surface {i} 240x128 pitch 1024 plane 0/0 at +0 -> an image in the surface's own pages\n"
                         for i in [67, 89])
        staged = ''.join(f'surface {i} 240x128 plane 0 -> a private image\n' for i in [67, 89])
        ci = direct + 'pipeline key: kernel ci_colormatrix\n'
        self.assertEqual(evidence(log, direct, ci, False)['pixels'], 245760)
        self.assertTrue(evidence(log, staged, ci, True)['producer_private'])
        for bad in (log.replace('control=1', 'control=0'), log.replace('views=0', 'views=3'),
                    log.replace('frame=0', 'frame=1'), log.replace('89', '67'),
                    log + 'is implemented in both', log + 'frame=9 wrong=123\n'):
            with self.assertRaises(RuntimeError):
                evidence(bad, direct, ci, False)
        for writer, reader in [(direct, direct), (direct + staged, ci), (staged, ci),
                               (direct.replace('67', '49'), ci), (direct, ci.replace('89', '1'))]:
            with self.assertRaises(RuntimeError):
                evidence(log, writer, reader, False)

    def test_hdmi_inventory_and_missing_execution(self):
        inventory = json.loads(self.cli('--list', '--only', 'xifb_hdmi', '--require', 'xifb_hdmi'))
        selected = [j for j in inventory['jobs'] if j['selected']]
        self.assertEqual([j['name'] for j in selected], ['xifb_hdmi'])
        self.assertTrue(selected[0]['required'])
        self.assertEqual(selected[0]['missing'], [])
        sys.path.insert(0, str(TOOLS))
        self.addCleanup(sys.path.pop, 0)
        import test as runner
        cases = runner.HDMI_CASES
        self.assertEqual(set(cases), {p.stem[5:] for p in (TOOLS.parent / 'harness/hdmi').glob('test_*.cpp')})
        self.assertTrue({'ddc', 'clock', 'catalog', 'timing_packet', 'eld', 'extensions',
                         'hotplug', 'audio', 'route', 'segments', 'adlp'} <= set(cases))
        # Successful processes without their own completion line cannot pass.
        for omitted in [None, *cases]:
            steps = [('run-' + case, ['/bin/echo', '' if case == omitted else marker])
                     for case, marker in cases.items()]
            folder = self.root / (omitted or 'control')
            folder.mkdir()
            r = runner.run_job(runner.Job('xifb_hdmi', 'cpu', steps), folder, 10)
            self.assertEqual(r['status'], 'failed' if omitted else 'passed')
            if omitted:
                self.assertEqual(r['failed_stage'], 'missing-' + omitted)
        failed = runner.Job('xifb_hdmi', 'cpu', [('run-ddc', ['/bin/sh', '-c', 'exit 9'])])
        self.assertEqual(runner.run_job(failed, self.root, 5)['failed_stage'], 'run-ddc')

    def test_required_adds_selection_and_fails_on_missing_inputs(self):
        self.cli('--only', 'shader_modes', '--require', 'gpu_archive', '--output', self.out, code=1)
        result = json.loads((self.out / 'results.json').read_text())
        self.assertEqual(result['summary']['required_skips'], ['gpu_archive'])
        self.assertEqual(result['jobs']['gpu_archive']['status'], 'skipped')
        self.assertEqual(result['jobs']['shader_modes']['status'], 'passed')
        self.assertFalse(result['summary']['fully_executed'])

    def test_optional_is_visible(self):
        self.cli('--only', 'gpu_archive', '--output', self.out)
        summary = json.loads((self.out / 'results.json').read_text())['summary']
        self.assertEqual(summary['passed'], 0)
        self.assertIn('gpu_archive', summary['skipped'])
        self.assertFalse(summary['fully_executed'])

    def test_no_stale_output_or_silent_empty_glob(self):
        for args in (['--only', 'never-existed'], ['--require', 'bad-*'], ['--jobs', '0'],
                     ['--timeout', '0'], ['--timeout', 'nan'], ['--provider', 'absent']):
            self.cli('--list', *args, code=2)
        self.out.mkdir()
        (self.out / 'results.json').write_text('preserve me')
        self.cli('--output', self.out, '--only', 'shader_modes', code=2)
        self.assertEqual((self.out / 'results.json').read_text(), 'preserve me')

    def test_manifest_includes_log_and_summary(self):
        self.cli('--only', 'shader_modes', '--output', self.out)
        self.cli('--verify', self.out)
        log = self.out / 'shader_modes/test.log'
        saved = log.read_bytes()
        log.write_bytes(saved + b'changed')
        self.cli('--verify', self.out, code=1)
        log.write_bytes(saved)
        (self.out / 'results.json').unlink()
        self.cli('--verify', self.out, code=1)

    def test_required_proof(self):
        # An intact report is still useful for a failed control, but it
        # cannot satisfy a CI gate for absent, skipped or unexecuted work.
        self.cli('--only', 'shader_modes', '--only', 'gpu_archive', '--output', self.out)
        self.cli('--verify', self.out)
        self.cli('--verify', self.out, '--require', 'shader_modes')
        self.cli('--verify', self.out, '--require', 'gpu_archive', code=1)
        self.cli('--verify', self.out, '--require', 'shader_modes', '--require', 'panel_depth', code=1)
        self.cli('--verify', self.out, '--require', 'not-a-job', code=2)
        self.cli('--verify', self.out, '--only', 'shader_modes', code=2)
        self.cli('--verify', self.out, '--same-revision', code=2)
        self.cli('--same-revision', '--only', 'shader_modes', code=2)

    def test_required_proof_checks_log_and_stages(self):
        sys.path.insert(0, str(TOOLS))
        self.addCleanup(sys.path.pop, 0)
        import test as runner
        self.cli('--only', 'shader_modes', '--output', self.out)
        result = self.out / 'results.json'
        sums = self.out / 'SHA256SUMS'
        original = result.read_text()
        for field, value in [('timed_out', True), ('returncode', 2), ('stage', 'another')]:
            data = json.loads(original)
            data['jobs']['shader_modes']['stages'][0][field] = value
            result.write_text(json.dumps(data))
            sums.write_text(runner.manifest(self.out))
            self.cli('--verify', self.out, '--require', 'shader_modes', code=1)
        data = json.loads(original)
        data['summary']['changed'] = ['git_head']
        result.write_text(json.dumps(data))
        sums.write_text(runner.manifest(self.out))
        self.cli('--verify', self.out, '--require', 'shader_modes', code=1)
        result.write_text(original)
        log = self.out / 'shader_modes/test.log'
        log.write_text('STAGE compile\n')
        sums.write_text(runner.manifest(self.out))
        self.cli('--verify', self.out, '--require', 'shader_modes', code=1)
        log.unlink()
        sums.write_text(runner.manifest(self.out))
        self.cli('--verify', self.out, '--require', 'shader_modes', code=1)

    def test_revision_pair(self):
        from unittest.mock import patch
        sys.path.insert(0, str(TOOLS))
        self.addCleanup(sys.path.pop, 0)
        import test as runner
        self.cli('--only', 'shader_modes', '--output', self.out)
        data = json.loads((self.out / 'results.json').read_text())
        data.update(dirty=False, revision='a' * 40)
        _, args = runner.options(['--only', 'shader_modes'])
        job = next(j for j in runner.jobs(args, self.out) if j.name == 'shader_modes')
        for head, worktree, expected in [('a' * 40, '', True), ('b' * 40, '', False),
                                         ('a' * 40, ' M file', False), (None, '', False)]:
            with patch.object(runner, 'git', side_effect=[head, worktree]):
                self.assertEqual(runner.check_required(self.out, data, [job], True), expected)
        data.update(dirty=True)
        self.assertFalse(runner.check_required(self.out, data, [job], True))

    def test_nested_success_needs_evidence(self):
        sys.path.insert(0, str(TOOLS))
        import test as runner
        for name, kind, message, status in [
            ('rust_missing', 'rust', 'done', 'failed'),
            ('rust_bad', 'rust', 'test result: ok. 1 passed; 1 failed; 0 ignored;', 'failed'),
            ('shim_t_missing', 'shim', 'ok   t_another', 'failed'),
            ('shim_t_duplicate', 'shim', 'ok   t_duplicate\nok   t_duplicate', 'failed'),
            ('shim_t_live', 'shim', 'ok   t_live', 'passed'),
            ('llvm_alone', 'shell', 'skipped: library absent', 'skipped'),
            ('lowlat', 'shell', 'SKIP: no encoder', 'skipped'),
            ('lowlat', 'shell', 'first step only', 'failed'),
            ('lowlat', 'shell', 'all ok', 'passed'),
        ]:
            out = self.root / message.replace('/', '-')
            out.mkdir()
            command = [sys.executable, '-IB', '-c', f'print({message!r})']
            job = runner.Job(name, kind, [('mock', command)])
            self.assertEqual(runner.run_job(job, out, 10)['status'], status, message)

    def test_failure_and_timeout_kill_the_child_tree(self):
        sys.path.insert(0, str(TOOLS))
        import test as runner
        marker = self.root / 'leaked'
        write = f'from pathlib import Path; Path({str(marker)!r}).touch()'
        py = [sys.executable, '-IB', '-c']
        for reason, cmd, timeout in (
            ('compile', py + ['raise SystemExit(9)'], 5),
            ('missing', [self.root / 'absent'], 5),
            ('timeout', py + [
                'import subprocess, time; subprocess.Popen(' +
                repr(py + ['import time; time.sleep(1.0); ' + write]) + '); time.sleep(15)'], .45),
        ):
            job = runner.Job(reason, 'cpu', [(reason, cmd), ('stale', py + [write])])
            r = runner.run_job(job, self.root, timeout)
            self.assertEqual(r['failed_stage'], reason)
            self.assertEqual(len(r['stages']), 1)
            self.assertEqual(r['stages'][0]['timed_out'], reason == 'timeout')
        time.sleep(1.1)
        self.assertFalse(marker.exists())


if __name__ == '__main__':
    unittest.main()
