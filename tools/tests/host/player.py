#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check AVPlayer evidence without invoking a decoder."""
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location('avplayer_check', Path(__file__).parents[1] / 'gpu/player.py')
player = importlib.util.module_from_spec(spec)
spec.loader.exec_module(player)


class Player(unittest.TestCase):
    image = '/a path/libnmxvt.dylib'
    reference = [f'{i:064x}' for i in range(90)]
    targets = [1, 28, 31, 62, 12, 59, 60, 29, 30, 74, 3, 89, 0, 61, 15, 87]

    def setUp(self):
        self.log = [f'xevt: decoder image {self.image}']
        self.log.append('xevt: decodeFrame 0x1: HEVC 700 bytes -> 0, picture 0, engine 3.5 ms')
        for i in self.targets:
            self.log.append(f'seek {i} sha256 {self.reference[i]} ms 2.500 footprint 1000')
        self.log.append('PASS AVPlayer x420')

    def check(self, lines):
        return player.verify('\n'.join(lines), self.image, 'x420', self.reference)

    def test_success(self):
        data = self.check(self.log)
        self.assertEqual([s['frame'] for s in data], self.targets)

    def test_refusals(self):
        for i, replacement in [(0, ''), (1, ''), (0, self.log[0]+'.old'), (2, ''), (2, self.log[3]),
                               (2, self.log[2].replace(self.reference[1], self.reference[0])),
                               (2, self.log[2].replace('2.500', '6000.0')),
                               (2, self.log[2].replace('1000', '0')), (-1, 'PASS AVPlayer 420v')]:
            lines = self.log[:]
            lines[i] = replacement
            with self.subTest(line=i, replacement=replacement), self.assertRaises(ValueError):
                self.check(lines)
        for extra in (self.log[2], self.log[0]+'.old', 'seek 0 truncated', 'FAIL seek'):
            with self.subTest(extra=extra), self.assertRaises(ValueError):
                self.check(self.log+[extra])


if __name__ == '__main__':
    unittest.main()
