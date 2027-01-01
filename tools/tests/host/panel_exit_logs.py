#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Offline input-mutation checks, independent of display or login state."""
from pathlib import Path
from runpy import run_path

verify = run_path(str(Path(__file__).resolve().parents[2] /
                      'panel60/repaint/tests/verify.py'))['verify']
capture = """panel 1920 1080 mode 1 band 30 90
band 0 plain 38160 0 0 1920 -1 -1 -1 0 0 1.01
band 0 injected 38160 8580 8580 10 42 339 67 8580 0 1.25
band 0 clean 38160 0 0 1920 -1 -1 -1 0 0 1.60
transition 1 1 2.120 50 menu 30.0 options 1024
web geometry 1920 1080 0 2 1
progress 1 1 30 41
transition 1 0 3.150 110 menu 30.0 options 0
band 1 returned 38160 0 0 1920 -1 -1 -1 0 0 3.64
web geometry 1334 921 1 0 1
progress 1 0 41 54
band 1 settled 38160 0 0 1920 -1 -1 -1 0 0 4.20
band 1 repaint 38160 0 0 1920 -1 -1 -1 0 0 4.65
finished 1 exits suspect 0
"""
trace = """ready 850 eligible=1
space 2 2000
sample 2 2001 full=1 regular=0 bar=0
space 3 3000
sample 3 3030 full=1 regular=1 bar=1
sample 3 3270 full=0 regular=1 bar=0
sample 3 3445 full=0 regular=1 bar=0
show exit 3460 visible=1 key=0 active=0 pass=1 y=1002 h=48
hide 3514 count=1 visible=0 active=0
"""
observed = verify(capture, trace, 1, True)
if observed['pulses'] != [dict(exit=1, delay_ms=310, visible_ms=54, toolbar_seen=True)]:
    raise AssertionError('valid control')
mutations = [
    ('mode 1', 'mode 0'), ('injected 38160 8580', 'injected 38160 0'),
    ('settled 38160 0', 'settled 38160 1'), ('band 1 repaint', 'band 2 repaint'),
    ('41 54', '41 41'), ('geometry 1920', 'geometry 1334'),
    ('suspect 0', 'suspect 1'), ('eligible=1', 'eligible=0'), ('pass=1', 'pass=0'),
    ('3445 full=0', '3445 full=1'), ('regular=1 bar=0', 'regular=1 bar=1'),
    ('3270', '3440'), ('3460', '3130'), ('show exit', 'show manual'),
    ('key=0', 'key=1'), ('h=48', 'h=90'), ('hide 3514', 'hide 3975'),
    ('hide 3514', 'show exit 3461\nhide 3514'), ('count=1 visible=0', 'count=1 visible=1'),
    ('space 3', 'hide 2010\nspace 3'), ('1 0 3.150', '1 0 9.150'),
]
for old, new in mutations:
    if (old in capture) == (old in trace):
        raise AssertionError(old)
    try:
        verify(capture.replace(old, new), trace.replace(old, new), 1, True)
    except ValueError:
        continue
    raise AssertionError('accepted invalid trace ' + old)
print(f'panel exit evidence: positive control and {len(mutations)} rejection cases OK')
