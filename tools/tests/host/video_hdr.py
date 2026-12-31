#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise evidence checks for the synthetic, no-B-frame HDR sequence."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'gpu'))
import video


class Sequence(unittest.TestCase):
    def setUp(self):
        self.ref = [f'{n:032x}' for n in range(90)]
        self.short = ['memory frame=1 footprint=35000', 'memory frame=12 footprint=39000',
                      'timing 12 samples, 12 consecutive PTS at 30 fps',
                      '12 pictures: 20.00 ms each, CPU 8.50 ms each, 0 errors, footprint=4567']
        self.short += [f'check frame={n+1} 3840x2160 {self.ref[n]}' for n in range(12)]

    def test_pool(self):
        result = video.hdr_evidence('\n'.join(self.short), self.ref[:12], 12)
        self.assertEqual(result['after_invalidation_bytes'], 4567)
        self.assertEqual(result['sampled_frames'], list(range(1, 13)))

    def test_bad_pool(self):
        good = '\n'.join(self.short)
        for bad in [good.replace(self.ref[3], 'a'*32), good.replace('3840', '1920'),
                    good.replace('12 consecutive', '11 consecutive'), good.replace('12 samples', '11 samples'),
                    good.replace('footprint=35000', 'footprint=0'), good.replace('footprint=4567', 'footprint=0'),
                    good.replace('frame=9 ', 'frame=8 '), good.replace('check frame=10 ', ''),
                    good + '\n' + self.short[1], good + '\n' + self.short[-1]]:
            with self.subTest(case=bad[:90]), self.assertRaises(RuntimeError):
                video.hdr_evidence(bad, self.ref[:12], 12)

    def test_long(self):
        rows = ['timing 9000 samples, 9000 consecutive PTS at 30 fps',
                '9000 pictures: 15.00 ms each, CPU 6.50 ms each, 0 errors, footprint=9100']
        rows.extend(f'memory frame={n} footprint={n+9000}' for n in [1, 120, *range(300,9001,300)])
        rows.extend(f'check frame={i+1} 3840x2160 {self.ref[i%90]}'
                    for i in [*range(0, 9000, 97), 8999])
        result = video.hdr_evidence('\n'.join(rows), self.ref, 9000)
        self.assertEqual(len(result['sampled_frames']), 94)
        self.assertEqual(len({(n-1)%90 for n in result['sampled_frames']}), 90)
        self.assertEqual(len(result['phys_footprint_bytes']), 32)
        for pos in (0, 1, 3, 5, 32, 34, 60, -1):
            invalid = rows.copy()
            invalid.pop(pos)
            with self.subTest(pos=pos), self.assertRaises(RuntimeError):
                video.hdr_evidence('\n'.join(invalid), self.ref, 9000)


if __name__ == '__main__':
    unittest.main()
