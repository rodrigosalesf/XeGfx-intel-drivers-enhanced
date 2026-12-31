#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Controls for a complete, correctly timed offscreen sequence."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'gpu'))
from stream_check import summarize, summarize_cadence


class Stream(unittest.TestCase):
    def setUp(self):
        self.lines = ['frame map_ns render_ns total_ns cpu_ns checked']
        for i in range(96):
            self.lines.append(f'{i} {i+1}000000 1000000 {i+2}000000 4000000 1048576')
        self.lines.extend(['PASS stream heap returned to zero', 'PASS stream used one provider'])

    def test_complete(self):
        s = summarize('\n'.join(self.lines))
        self.assertEqual(s['frames'], 96)
        self.assertEqual(s['checked_pixels'], 100663296)
        self.assertEqual(s['total_ns']['median'], 49500000)
        self.assertEqual(s['total_ns']['p95'], 93000000)
        self.assertEqual(s['total_ns']['p99'], 97000000)
        self.assertEqual(s['over_60hz_budget'], 81)

    def test_cadence(self):
        frames = [f'frame {i} 1 5 20000000 {int(i % 6 == 0)} 262144' for i in range(96)]
        libs = [f'library {i} 100 262144' for i in range(16)]
        src = ['period 1 60', *frames, *libs, 'PASS cadence used one provider']
        data = summarize_cadence('\n'.join(src))
        self.assertEqual(data['over_budget'], 96)
        self.assertEqual(data['checked_pixels'], 112 * 512 * 512)
        self.assertEqual(data['requests'], 16)
        self.assertEqual(data['tick_gaps'], 0)
        for index, replacement in [(0, 'period 1 0'), (1, 'frame 0 1 5 100 0 262144'),
                                   (2, 'frame 1 0 5 100 0 262144'), (3, frames[1]),
                                   (97, 'library 0 0 262144'), (98, 'library 1 2 3'), (-1, 'FAIL')]:
            with self.subTest(index=index), self.assertRaises(ValueError):
                lines = src[:]
                lines[index] = replacement
                summarize_cadence('\n'.join(lines))

    def test_broken(self):
        for index, new in [(0, ''), (1, self.lines[2]), (1, self.lines[1][:-1]),
                           (1, '0 1 2 3 0 1048576'), (2, '1 1 1 3 1 1048576'),
                           (3, '2 -1 2 1 1 1048576'), (-2, 'FAIL'), (-1, 'FAIL')]:
            with self.subTest(index=index, line=new), self.assertRaises(ValueError):
                lines = self.lines[:]
                lines[index] = new
                summarize('\n'.join(lines))
        for lines in (self.lines[:-1], self.lines + ['extra']):
            with self.assertRaises(ValueError):
                summarize('\n'.join(lines))


if __name__ == '__main__':
    unittest.main()
