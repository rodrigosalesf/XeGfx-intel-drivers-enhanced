#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Analyze one complete pace log, keeping zero and late presentations visible."""
import json
import math
from pathlib import Path
import re
import sys


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def timestamp_ns(s):
    # pace prints seconds to nine decimal places. A float subtraction at
    # long uptimes can turn an exact 16.670000 ms into an over-budget gap.
    require(re.fullmatch(r'(?:0|[0-9]+[.][0-9]{9})', s), 'bad timestamp')
    return int(s.replace('.', ''))


def stats(values):
    if not values:
        return None
    values = sorted(values)
    return {key: round(values[math.ceil(len(values) * p) - 1], 6)
            for key, p in [('p50', .50), ('p95', .95), ('p99', .99), ('max', 1)]}


def parse(text):
    rows = [s.split() for s in text.splitlines() if s.strip()]

    def one(key, size):
        hits = [r for r in rows if r[0] == key]
        require(len(hits) == 1 and len(hits[0]) == size, 'missing or duplicate ' + key)
        return hits[0]

    provider = one('provider', 2)[1]
    require(re.fullmatch(r'[0-9A-F]{8}(-[0-9A-F]{4}){3}-[0-9A-F]{12}', provider), 'provider')
    _, buffers, scene, policy, w, warm, f, count = one('config', 8)
    require(buffers in ('2', '3') and scene in ('flat', 'layers', 'glass', 'resize', 'glassresize') and
            policy in ('fresh', 'latest') and (w, warm, f, count) == ('warm','30','frames','240'), 'config')
    warm, count = int(warm), int(count)
    _, num, den = one('period', 3)
    require(int(den) > 0 and int(num) > 0 and 59 <= int(den)/int(num) <= 61, 'not a 60 Hz test')
    period = int(num)*1000/int(den)
    _, visible, label, checks, state, active = one('visible', 6)
    require((label, state) == ('checks', 'active'), 'invalid visibility fields')
    composition = None
    if scene in ('glass', 'resize', 'glassresize'):
        details = one('composition', 14)
        require(details[2::2] == ['resize','changes','width_min','width_max',
                                  'reduced_transparency','reduced_motion'], 'composition fields')
        effect = 'glass' if 'glass' in scene else 'material'
        resize, changes, low, high, transparency, motion = map(int, details[3::2])
        require(details[1] == effect and resize == int('resize' in scene) and
                transparency in (0,1) and motion in (0,1), 'effect not attached or unexpected preferences')
        require(high == 640 and (60 <= changes <= int(checks) and 544 <= low <= 550 if resize
                                 else changes == 0 and low == 640), 'insufficient window motion')
        composition = dict(effect=effect, resize=bool(resize), changes=changes, min_width=low, max_width=high,
                           reduced_transparency=bool(transparency), reduced_motion=bool(motion))
    require(len(rows) == warm + count + 7 + int(composition is not None), 'unexpected log records')
    require(active == '1' and 0 < int(checks)*.95 <= int(visible) <= int(checks), 'not sufficiently visible')
    frames = [r for r in rows if r[0] == 'frame']
    require(len(frames) == warm+count, 'truncated run')
    last_tick = last_request = 0
    for i, row in enumerate(frames):
        require(len(row) == 10 and int(row[1]) == i and int(row[2]) > last_tick, 'frame index/tick')
        require(0 <= int(row[4]) <= int(row[5]) and row[6] in ('0','1','2') and
                int(row[7]) >= 0 and int(row[3]) >= 0, 'bad sample')
        row[8], row[9] = timestamp_ns(row[8]), timestamp_ns(row[9])
        require(row[9] > last_request, 'request order')
        require((int(row[7]) > 0 or not row[8]) and
                (not row[8] or row[8] >= row[9]), 'presentation clock')
        last_request = row[9]
        last_tick = int(row[2])

    def valid(row):
        return row[7] == '1' and row[8] > 0

    observed = frames[warm:]
    shown = [r[8] for r in observed if valid(r)]
    completed = sum(r[6] == '1' for r in observed)
    require(one('measured', 6) == ['measured',str(count),'completed',str(completed),'presented',str(len(shown))],
            'summary mismatch')
    # Span zero callbacks rather than silently turning them into t=0.
    # A gap including a skipped drawable is counted just once.
    gaps_ns = [b-a for a, b in zip(shown, shown[1:])]
    gaps = [n / 1e6 for n in gaps_ns]
    require(gaps and min(gaps) > 0, 'no monotonic presentation series')
    missed = [v > period*1.5 for v in gaps]
    streak = longest = 0
    for m in missed:
        streak = streak+1 if m else 0
        longest = max(longest, streak)
    samples = [r for r in rows if r[0] == 'system']
    require(len(samples) == 2 and all(len(r)==7 for r in samples) and
            [int(r[1]) for r in samples] == [warm, warm+count-1], 'system samples')
    a,b = samples
    elapsed = float(b[2])-float(a[2])
    require(math.isfinite(elapsed) and elapsed > 0, 'system clock')
    desktop = None
    require(all(float(r[2]) > 0 and all(int(x) >= 0 for x in r[3:]) or
                (float(r[2]) > 0 and r[3:] == ['-1']*4) for r in samples), 'invalid system sample')
    require((a[3] == '-1') == (b[3] == '-1'), 'incomplete driver counters')
    if a[3] != '-1':
        delta = [int(y)-int(x) for x,y in zip(a[3:], b[3:])]
        require(min(delta)>=0, 'driver counters reset')
        desktop = dict(live=delta[0], copied=delta[1], failed=delta[2], trace_drops=delta[3],
                       duration_s=round(elapsed,6), live_per_s=round(delta[0]/elapsed,3))
    return dict(provider=provider, buffers=int(buffers), scene=scene, policy=policy,
                visible_checks=int(visible), checks=int(checks), period_ms=round(period,6),
                warm=warm, warm_unconfirmed=sum(not valid(r) for r in frames[:warm]),
                requested=count, completed=completed, presented=len(shown), intervals=len(gaps),
                unconfirmed=count-len(shown), fps=round(1e9*len(gaps_ns)/sum(gaps_ns),4),
                skipped_ticks=int(observed[-1][2])-int(observed[0][2])-count+1,
                pacing_ms=stats(gaps), over_16_67=sum(n > 16_670_000 for n in gaps_ns),
                exact_16_67=sum(n == 16_670_000 for n in gaps_ns),
                within_10pc=sum(.9*period<=x<=1.1*period for x in gaps),
                under_half=sum(x<.5*period for x in gaps), long_gaps=sum(missed),
                longest_streak=longest, two_cycles=sum(1.5*period < x <= 2.5*period for x in gaps),
                three_plus=sum(x>2.5*period for x in gaps),
                acquire_ms=stats([int(r[4])/1e6 for r in observed]),
                through_commit_ms=stats([int(r[5])/1e6 for r in observed]),
                request_to_screen_ms=stats([(r[8]-r[9])/1e6 for r in observed if valid(r)]),
                desktop=desktop, composition=composition)


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('usage: analyze.py FRAMES.log')
    result = parse(Path(sys.argv[1]).read_text())
    print(json.dumps(result,indent=2,allow_nan=False))
    if result['unconfirmed'] or result['completed'] != result['requested']:
        raise SystemExit(25)
