#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run XeGfx contracts on macOS, keeping optional inputs and omissions visible.

CLI and reporting contract inspired by WhateverXe-Enhanced d0065a4.
See tools/tests/README.md for execution boundaries and examples.
"""
import argparse
import concurrent.futures
import fnmatch
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
import signal
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from xe_test_jobs import EXCLUDED, HDMI_CASES, Job, ROOT, jobs
sys.path.pop(0)


def sha256(file):
    h = hashlib.sha256()
    with file.open('rb') as stream:
        for block in iter(lambda: stream.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def manifest(root):
    # Archive tests stage symlinks to installed runtime helpers. Never follow
    # those links while collecting a local report.
    rows = []
    for file in sorted(root.rglob('*')):
        if file == root / 'SHA256SUMS' or file.is_symlink() or not file.is_file():
            continue
        rel = file.relative_to(root).as_posix()
        if any(c in rel for c in '\r\n\\'):
            raise ValueError('invalid evidence file name')
        rows.append(f'{sha256(file)}  {rel}\n')
    return ''.join(rows)


def check_required(folder, report, required, same_revision):
    """Compare the report with the current job contracts, including stage order."""
    summary = report['summary']
    if summary['changed'] or summary['failed'] or summary['required_skips']:
        return False
    if same_revision:
        if (not report['revision'] or report['dirty'] is not False or
                report['revision'] != git('rev-parse', 'HEAD') or
                git('status', '--porcelain', '--untracked-files=normal') != ''):
            return False
    for job in required:
        row = report['jobs'][job.name]
        path = folder / job.name / 'test.log'
        if (row['status'] != 'passed' or row['kind'] != job.kind or
                row.get('cases', {}).get('ignored') or path.is_symlink() or
                path.parent.is_symlink() or not path.is_file()):
            return False
        stages = row['stages']
        expected = [name for name, _ in job.steps]
        if (not expected or [s['stage'] for s in stages] != expected or
                any(s['timed_out'] is not False or s['returncode'] != 0 for s in stages)):
            return False
        labels = [line[6:] for line in path.read_text(errors='replace').splitlines()
                  if line.startswith('STAGE ')]
        if labels != expected:
            return False
    return True


def verify(folder, required=(), same_revision=False):
    sums = folder / 'SHA256SUMS'
    result = folder / 'results.json'
    try:
        valid = (sums.is_file() and not sums.is_symlink() and result.is_file()
                 and not result.is_symlink() and sums.read_text() == manifest(folder))
        if valid and required:
            valid = check_required(folder, json.loads(result.read_text()), required, same_revision)
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        valid = False
    if required:
        print('Required evidence OK' if valid else 'Missing, failed or inconsistent required evidence')
    else:
        print('Evidence OK' if valid else 'Incomplete or changed evidence')
    return int(not valid)


def git(*args):
    try:
        return subprocess.check_output(['git', *args], cwd=ROOT, text=True,
                                       stderr=subprocess.DEVNULL, timeout=10).strip()
    except (OSError, subprocess.SubprocessError):
        return None


def terminate_tree(proc):
    # Every stage gets its own process group, including compiler subprocesses.
    # A descendant can outlive the shell even after the shell receives TERM.
    try:
        os.killpg(proc.pid, signal.SIGTERM)
        # Reap the leader before probing descendants. On Darwin a second
        # killpg against a group of zombies can otherwise report EPERM.
        try:
            proc.wait(timeout=.25)
        except subprocess.TimeoutExpired:
            pass
        os.killpg(proc.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    except PermissionError:
        if proc.poll() is None:
            proc.kill()
    proc.wait()


def run_job(job, output, timeout):
    start = time.monotonic()
    folder = output / job.name
    folder.mkdir(mode=0o700)
    result = dict(kind=job.kind, status='passed', stages=[])
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE='1', **job.env)
    path = folder / 'test.log'
    with path.open('x') as log:
        for label, command in job.steps:
            print('STAGE', label, file=log, flush=True)
            timed_out = False
            before = time.monotonic()
            try:
                proc = subprocess.Popen(command, cwd=ROOT, env=env, start_new_session=True,
                                        stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
                try:
                    code = proc.wait(timeout=max(0, start + timeout - before))
                except subprocess.TimeoutExpired:
                    terminate_tree(proc)
                    timed_out, code = True, 124
                    print('Job deadline reached', file=log)
                except BaseException:
                    terminate_tree(proc)
                    raise
            except OSError as exc:
                print(exc, file=log)
                code = 127
            result['stages'].append(dict(stage=label, returncode=code, timed_out=timed_out,
                                         seconds=round(time.monotonic() - before, 3)))
            if code:
                result.update(status='failed', failed_stage=label)
                break
    if job.name == 'xifb_hdmi' and result['status'] == 'passed':
        completed = []
        stage = None
        for line in path.read_text(errors='replace').splitlines():
            if line.startswith('STAGE '):
                stage = line[6:]
            elif stage and stage.startswith('run-') and stage[4:] in HDMI_CASES:
                if line.startswith(HDMI_CASES[stage[4:]]):
                    completed.append(stage[4:])
        result['completed'] = completed
        for case in HDMI_CASES:
            if completed.count(case) != 1:
                result.update(status='failed', failed_stage='missing-' + case)
                break
    if job.kind in ('rust', 'shim') or job.name in ('llvm_alone', 'lowlat'):
        content = path.read_text(errors='replace')
        if job.kind == 'rust':
            counts = re.findall(r'^test result: \w+\. (\d+) passed; (\d+) failed; (\d+) ignored;', content, re.M)
            result['cases'] = {k: sum(int(r[i]) for r in counts)
                               for i, k in enumerate(('passed', 'failed', 'ignored'))}
            if result['status'] == 'passed' and (not result['cases']['passed'] or result['cases']['failed']):
                result.update(status='failed', failed_stage='cargo-summary')
        elif job.kind == 'shim':
            case = job.shim_case or job.name.removeprefix('shim_')
            completed = re.findall(r'^ok[ \t]+' + re.escape(case) + '$', content, re.M)
            if result['status'] == 'passed' and len(completed) != 1:
                result.update(status='failed', failed_stage='missing-execution')
        else:
            omissions = re.findall(r'^skip(?:ped)?: .*$', content, re.I | re.M)
            if omissions and result['status'] == 'passed':
                result.update(status='skipped', missing=omissions)
            elif result['status'] == 'passed' and not content.rstrip().endswith('\nall ok'):
                result.update(status='failed', failed_stage='missing-execution')
    result['seconds'] = round(time.monotonic() - start, 3)
    return result


def options(argv):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--list', action='store_true', help='show the full inventory, requirements and selection')
    for name, helptext in [('only', 'select jobs'), ('require', 'also select jobs and fail on missing inputs')]:
        p.add_argument('--' + name, action='append', default=[], metavar='GLOB', help=helptext + ' (repeatable)')
    p.add_argument('--jobs', type=int, default=3, help='maximum parallel host jobs')
    p.add_argument('--timeout', type=float, default=900, help='total seconds per job including compilation')
    p.add_argument('--output', type=Path, help='new evidence directory (default: private temporary directory)')
    p.add_argument('--verify', type=Path, help='verify an existing evidence directory and exit')
    p.add_argument('--same-revision', action='store_true',
                   help='require clean evidence matching this clean checkout with --verify and --require')
    for flag, description in [('gpu', 'allow local GPU and VideoToolbox jobs'),
                              ('long-hdr', 'allow the 9000-frame media job'),
                              ('fixtures', 'include installer/mux mocks and g15 script fixtures'),
                              ('cargo', 'include both locked offline Rust suites')]:
        p.add_argument('--' + flag, action='store_true', help=description)
    files = ('provider', 'translator', 'peer_translator', 'llvm', 'chrome')
    dirs = ('xnu_ref', 'video_bin', 'vk_include', 'plugin_sdk', 'kext_sdk', 'ogkm', 'web_deps', 'deps')
    for name in files + dirs:
        p.add_argument('--' + name.replace('_', '-'), type=Path,
                       metavar='FILE' if name in files else 'DIR')
    a = p.parse_args(argv)
    if a.jobs < 1 or not math.isfinite(a.timeout) or a.timeout <= 0:
        p.error('jobs and timeout must be positive and finite')
    if a.gpu and os.geteuid() == 0:
        p.error('run GPU tests as the logged-in user')
    for name in files + dirs:
        path = getattr(a, name)
        if path is not None:
            if not (path.is_file() if name in files else path.is_dir()):
                p.error('invalid input --' + name.replace('_', '-'))
            setattr(a, name, path.resolve())
    if a.video_bin and not (a.video_bin / 'libnmxvt.dylib').is_file():
        p.error('expected libnmxvt.dylib in --video-bin')
    if a.deps and not a.vk_include:
        a.vk_include = a.deps / 'Vulkan-Headers/include'
    if a.vk_include and not (a.vk_include / 'vulkan/vulkan.h').is_file():
        p.error('expected vulkan/vulkan.h in the Vulkan include directory')
    if a.output and (a.output.exists() or a.output.is_symlink()):
        p.error('output must be a new directory')
    return p, a


def main(argv=None):
    p, a = options(argv)
    if a.same_revision and not (a.verify and a.require):
        p.error('--same-revision needs --verify and --require')
    if a.verify and (a.only or a.output or a.list):
        p.error('use --verify alone for integrity or with --require for job results')
    if a.verify and not a.require:
        return verify(a.verify)
    plan = list(jobs(a, Path('<output>')))
    names = {j.name for j in plan}
    if len(names) != len(plan):
        p.error('duplicate job names')
    for pattern in a.only + a.require:
        if not any(fnmatch.fnmatchcase(name, pattern) for name in names):
            p.error('no registered job matches ' + pattern)
    if a.verify:
        required = [j for j in plan if any(fnmatch.fnmatchcase(j.name, pat) for pat in a.require)]
        return verify(a.verify, required, a.same_revision)
    inventory = {}
    for job in plan:
        required = any(fnmatch.fnmatchcase(job.name, pat) for pat in a.require)
        selected = required or not a.only or any(fnmatch.fnmatchcase(job.name, pat) for pat in a.only)
        missing = [k for k in job.requires if not getattr(a, k)]
        if job.name in EXCLUDED:
            missing.append(EXCLUDED[job.name])
        inventory[job.name] = dict(name=job.name, kind=job.kind, requires=list(job.requires),
                                   selected=selected, required=required, missing=missing)
    if a.list:
        print(json.dumps(dict(jobs=list(inventory.values()), excluded=EXCLUDED), indent=2))
        return 0

    if a.output:
        a.output.mkdir(mode=0o700, parents=True, exist_ok=False)
        out = a.output.resolve()
    else:
        out = Path(tempfile.mkdtemp(prefix='xegfx-tests-')).resolve()
    revision = git('rev-parse', 'HEAD')
    dirty = git('status', '--porcelain', '--untracked-files=normal')
    files = {k: getattr(a, k) for k in ('provider', 'translator', 'peer_translator', 'llvm', 'chrome') if getattr(a, k)}
    if a.video_bin:
        files.update({x.name: x for x in a.video_bin.glob('xevt*dylib') if x.is_file()})
        if (a.video_bin / 'libnmxvt.dylib').is_file():
            files['libnmxvt.dylib'] = a.video_bin / 'libnmxvt.dylib'
    hashes = {name: sha256(path) for name, path in files.items()}
    results, host, serial = {}, [], []
    for job in jobs(a, out):
        data = inventory[job.name]
        if not data['selected']:
            results[job.name] = dict(kind=job.kind, status='not_selected')
        elif data['missing']:
            results[job.name] = dict(kind=job.kind, status='skipped', missing=data['missing'])
        elif job.kind == 'gpu' or job.name == 'lowlat' or job.kind == 'rust':
            serial.append(job)
        else:
            host.append(job)
    # Isolate GPU measurements from compiles and avoid concurrent Cargo target locks.
    with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as pool:
        pending = {pool.submit(run_job, job, out, a.timeout): job for job in host}
        for future in concurrent.futures.as_completed(pending):
            results[pending[future].name] = future.result()
    for job in serial:
        results[job.name] = run_job(job, out, a.timeout)
    failures = sorted(k for k, r in results.items() if r['status'] == 'failed')
    skipped = {k: r['missing'] for k, r in results.items() if r['status'] == 'skipped'}
    not_selected = sum(r['status'] == 'not_selected' for r in results.values())
    ignored = sum(r.get('cases', {}).get('ignored', 0) for r in results.values())
    changed = [k for k, path in files.items() if not path.is_file() or sha256(path) != hashes[k]]
    if git('rev-parse', 'HEAD') != revision:
        changed.append('git_head')
    if dirty == '' and git('status', '--porcelain', '--untracked-files=normal') != '':
        changed.append('git_worktree')
    required_skips = sorted(k for k in skipped if inventory[k]['required'])
    summary = dict(passed=sum(r['status'] == 'passed' for r in results.values()),
                   failed=failures, skipped=skipped, required_skips=required_skips,
                   not_selected=not_selected, ignored_cases=ignored, changed=changed,
                   fully_executed=not (failures or skipped or not_selected or changed or ignored))
    report = dict(schema=3, revision=revision, dirty=None if dirty is None else bool(dirty),
                  platform=platform.system(), machine=platform.machine(), inputs_sha256=hashes,
                  summary=summary, jobs=results)
    (out / 'results.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')
    (out / 'SHA256SUMS').write_text(manifest(out))
    print(json.dumps(dict(summary, output=str(out)), indent=2))
    return int(bool(failures or required_skips or changed))


if __name__ == '__main__':
    sys.exit(main())
