#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Bounded, serial, opt-in client runs on one qualified Acer. Never invoked by CI."""
import ctypes as ct
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from analyze import parse, require
import snapshot

FORWARD = ('3 flat fresh', '2 layers fresh', '3 layers fresh', '3 layers latest', '2 layers latest')
WINDOWS = ('3 layers latest', '3 glass latest', '3 resize latest', '3 glassresize latest')
PLANS = {'windows': WINDOWS + tuple(reversed(WINDOWS)), 'glassresize': (WINDOWS[-1],),
         'pair': ('3 flat latest', '3 layers latest'),
         'matrix': FORWARD + tuple(reversed(FORWARD)),
         'control': ('3 flat latest',),
         'load': ('3 layers latest',)}
FIELDS = ('live copied failed unknown bad drops intervals over1667 long three idle '
          'handoff prepare latch request_ns build_ns wait_ns').split()


def save(path, info):
    path.write_text(json.dumps(info, indent=2, allow_nan=False) + '\n')


def counter():
    # Only after snapshot() has qualified the target. Same PIPE_FRMCOUNT_A
    # as xifbMeasureHz. Bracket the entire process, never poll per frame.
    snapshot.awake()
    fn = ct.CDLL(None, use_errno=True).sysctlbyname
    fn.argtypes = [ct.c_char_p, ct.c_void_p, ct.POINTER(ct.c_size_t), ct.c_void_p, ct.c_size_t]
    fn.restype = ct.c_int
    value, size, selector = ct.c_uint32(), ct.c_size_t(4), ct.c_uint32(0x70040)
    lo = time.monotonic_ns()
    if fn(b'debug.xefb_reg', ct.byref(value), ct.byref(size), ct.byref(selector), 4) or size.value != 4:
        raise OSError(ct.get_errno(), 'no pipe frame count')
    return dict(lo=lo, hi=time.monotonic_ns(), count=value.value)


def rate(first, last):
    elapsed = last['hi'] - first['lo']
    require(first['lo'] <= first['hi'] < last['lo'] <= last['hi'] and elapsed >= 1_000_000_000,
            'invalid counter sample')
    frames = (last['count'] - first['count']) % (1 << 32)
    hz = frames * 1e9 / elapsed
    return dict(frames=frames, seconds=elapsed / 1e9, hz=round(hz, 4),
                first=first, last=last)


def worker():
    try:
        reply = snapshot.query('xeaccel_panel60')
    except subprocess.CalledProcessError:
        return None  # Optional, e.g. the installed ACI-R1 does not expose it.
    parts = reply.split()
    require(len(parts) == 1 + len(FIELDS) and parts[0] == 'v=1', 'unexpected worker schema')
    data = {k: int(v) for k, v in (x.split('=') for x in parts[1:])}
    require(set(data) == set(FIELDS) and min(data.values()) >= 0, 'invalid worker counters')
    return data


def delta(before, after):
    if before is None and after is None:
        return None
    require(before is not None and after is not None, 'worker became unavailable')
    d = {k: after[k] - before[k] for k in FIELDS}
    require(min(d.values()) >= 0, 'worker counters reset')
    require(d['intervals'] <= d['live'] and
            d['intervals'] >= d['over1667'] >= d['long'] >= d['three'] >= d['idle'] and
            d['long'] == d['handoff'] + d['prepare'] + d['latch'], 'inconsistent worker partition')
    return d


def mappings():
    try:
        first = snapshot.query('xeaccel_panel_nomap')
    except subprocess.CalledProcessError:
        return None
    return dict(nomap=int(first), latemap=int(snapshot.query('xeaccel_panel_latemap')),
                mapfailed=int(snapshot.query('xeaccel_panel_mapfailed')))


def run(dest, app, config):
    dest.mkdir(mode=0o700)
    require(b'AC Power' in snapshot.output('/usr/bin/pmset', '-g', 'batt'), 'run on AC power')
    pre = snapshot.snapshot()
    save(dest / 'before.json', pre)
    m0 = mappings()
    x = worker()
    env = dict(HOME=os.environ['HOME'], TMPDIR=os.environ['TMPDIR'],
               LC_ALL='C', PATH='/usr/bin:/usr/sbin:/bin:/sbin')
    with (dest / 'frames.log').open('wb') as out, (dest / 'client.log').open('wb') as err:
        begin = counter()
        completed = subprocess.run([app, *config.split()], cwd=dest, env=env, timeout=30,
                                   stdout=out, stderr=err)
        end = counter()
    y = worker()
    m1 = mappings()
    post = snapshot.snapshot()
    save(dest / 'after.json', post)
    info = dict(config=config, exit=completed.returncode, pipe=rate(begin, end), before=x, after=y)
    save(dest / 'run.json', info)
    info['worker'] = delta(x, y)
    require((m0 is None) == (m1 is None), 'mapping counters unavailable')
    info['mapping'] = None if m0 is None else {k: m1[k]-v for k, v in m0.items()}
    result = parse((dest / 'frames.log').read_text())
    info['client'] = result
    save(dest / 'run.json', info)
    require(config.split() == [str(result['buffers']), result['scene'], result['policy']], 'client mismatch')
    require(pre['boot'] == post['boot'] and pre['power'] == post['power'] and
            pre['registers'] == post['registers'], 'power or mode changed')
    require(59 <= info['pipe']['hz'] <= 61, 'unexpected pipe rate')
    require(completed.returncode == 0 and result['completed'] == result['presented'] == 240,
            'incomplete presentation series')
    if info['mapping'] is not None:
        m = info['mapping']
        require(m['nomap'] > 0 and m['latemap'] == m['mapfailed'] == 0,
                'check deferred mapping eligibility and fallback')
    if result['desktop'] is not None:
        require(not any(result['desktop'][k] for k in ('failed','copied','trace_drops')),
                'check global observation counters')
    if info['worker'] is not None:
        require(info['worker']['intervals'] > 0 and
                not any(info['worker'][k] for k in ('unknown','failed','copied','bad','drops')),
                'check worker coverage before comparing intervals')
    print(dest.name, config, 'Hz', info['pipe']['hz'], 'FPS', result['fps'],
          'p95 ms', result['pacing_ms']['p95'], 'long', result['long_gaps'], flush=True)
    return result['provider']


def main():
    if len(sys.argv) != 4 or sys.argv[3] not in PLANS:
        raise SystemExit('usage: record.py CLIENT NEW_DIRECTORY control|load|pair|matrix|glassresize|windows')
    require(os.geteuid() != 0, 'use a normal user account')
    app, dest, plan = Path(sys.argv[1]).resolve(strict=True), Path(sys.argv[2]), PLANS[sys.argv[3]]
    snapshot.output('/usr/bin/codesign', '--verify', '--strict', app)
    dest.mkdir(mode=0o700)
    digest = hashlib.sha256(app.read_bytes()).hexdigest()
    save(dest / 'plan.json', dict(plan=plan, sha256=digest))
    provider = None
    for i, cfg in enumerate(plan, 1):
        require(hashlib.sha256(app.read_bytes()).hexdigest() == digest, 'client changed')
        current = run(dest / f'p{i:02}', app, cfg)
        require(provider is None or provider == current, 'mixed providers')
        provider = current
    save(dest / 'done.json', dict(provider=provider, runs=len(plan), sha256=digest))


if __name__ == '__main__':
    main()
