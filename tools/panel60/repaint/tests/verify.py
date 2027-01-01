#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Cross-check two independent processes in a manual transition test."""
import argparse
import json
from pathlib import Path
import re


def check(ok, description):
    if not ok:
        raise ValueError(description)


def verify(capture, trace, count, video):
    """Accept only a complete fixture run paired with a fresh --trace run."""
    check(1 <= count <= 8, 'cycle count')
    pixels, injected = (38160, 8580) if video else (172260, 20540)
    rows = capture.splitlines()
    check(rows and rows[0] == 'panel 1920 1080 mode 1 band 30 90' and
          rows[-1] == f'finished {count} exits suspect 0', 'incomplete, wrong setup or residue')
    bands = [s.split() for s in rows if s.startswith('band ')]
    expected = [(0, k) for k in ('plain', 'injected', 'clean')]
    expected += [(i, k) for i in range(1, count+1) for k in ('returned', 'settled', 'repaint')]
    check(len(bands) == len(expected), 'missing band sample')
    last = -1
    for parts, (i, label) in zip(bands, expected):
        check(len(parts) == 13 and parts[1:3] == [str(i), label], 'sample order')
        wrong = injected if label == 'injected' else 0
        check([int(x) for x in parts[3:6]] == [pixels, wrong, wrong], 'pixel control or residue')
        check(float(parts[12]) > last, 'sample timestamps')
        last = float(parts[12])
    transitions = [s.split() for s in rows if s.startswith('transition ')]
    sequence = [[str(i), state] for i in range(1, count+1) for state in ('1', '0')]
    check([t[1:3] for t in transitions] == sequence, 'missing or repeated transition')
    progress = [s.split() for s in rows if s.startswith('progress ')]
    if video:
        check([t[1:3] for t in progress] == sequence and
              all(len(t) == 5 and int(t[4]) > int(t[3]) for t in progress), 'frozen player')
        check(rows.count('web geometry 1920 1080 0 2 1') == count and
              rows.count('web geometry 1334 921 1 0 1') >= count, 'wrong video window')
    else:
        check(not progress, 'not a native fixture')
    log = trace.splitlines()
    check(log and re.fullmatch(r'ready \d+ eligible=1', log[0]), 'inactive helper')
    events = [s.split() for s in log[1:]]
    check(all(e and e[0] in ('space', 'sample', 'show', 'hide') for e in events), 'unexpected event')
    marks = [i for i, e in enumerate(events) if e[0] == 'space']
    check(len(marks) == 2*count and marks[0] == 0, 'unexpected Space count')
    marks.append(len(events))
    times = []
    for event, (start, stop) in enumerate(zip(marks, marks[1:])):
        block = events[start:stop]
        epoch, ms = block[0][1:]
        ms = int(ms)
        now = float(transitions[event][3])*1000
        check(ms-150 <= now < ms+2400, 'unrelated clocks or windows')
        check(len(block) >= 2, 'no geometry')
        entry = event % 2 == 0
        samples = block[1:] if entry else block[1:-2]
        check(samples and all(len(s) == 6 and s[:2] == ['sample', epoch] and
                              ms <= int(s[2]) <= ms+2400 for s in samples), 'event order')
        if entry:
            check(any(s[3] == 'full=1' for s in samples), 'no fullscreen observed')
            continue
        show, hide = block[-2:]
        check(show[:2] == ['show', 'exit'] and show[3:] ==
              ['visible=1', 'key=0', 'active=0', 'pass=1', 'y=1002', 'h=48'], 'invalid panel')
        check(hide[0] == 'hide' and hide[2:] ==
              [f'count={event//2+1}', 'visible=0', 'active=0'], 'panel did not close')
        begin, end = int(show[2]), int(hide[1])
        stable = [int(s[2]) for s in samples[-2:]
                  if s[3:] == ['full=0', 'regular=1', 'bar=0']]
        check(len(stable) == 2 and stable[0]+110 <= stable[1] <= begin, 'toolbar not settled')
        i = event//2
        enter = float(transitions[event-1][3])*1000
        prior = float(bands[2+3*i][12])*1000
        settled = float(bands[4+3*i][12])*1000
        check(prior < enter < now <= begin < end < settled and 45 <= end-begin <= 180,
              'expected one short pulse after exit and before the settled sample')
        times.append(dict(exit=i+1, delay_ms=round(begin-now, 1), visible_ms=end-begin,
                          toolbar_seen=any(s[5] == 'bar=1' for s in samples)))
    return dict(exits=count, pulses=times, pixels_per_sample=pixels,
                injected_detected=injected, video_progress=len(progress),
                post_exit_samples=count*3, wrong_pixels=0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('trace', type=Path)
    parser.add_argument('count', type=int)
    parser.add_argument('kind', choices=['native', 'video'])
    args = parser.parse_args()
    print(json.dumps(verify(args.capture.read_text(), args.trace.read_text(),
                            args.count, args.kind == 'video'), indent=2))
