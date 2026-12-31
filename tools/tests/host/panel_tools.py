# SPDX-License-Identifier: BSD-2-Clause
"""Deterministic validation of the display-only samplers. No device access."""
import importlib.util
from pathlib import Path
import unittest


def load(name):
    base = Path(__file__).resolve().parents[2] / 'panel60'
    spec = importlib.util.spec_from_file_location(name, base/(name+'.py'))
    obj = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(obj)
    return obj


analyze = load('analyze')
snap = load('snapshot')
record = load('record')


def fixture():
    lines = ['provider 00000000-0000-0000-0000-000000000000',
             'config 3 layers latest warm 30 frames 240',
             'period 16664485 1000000000', 'system 30 2.0 1000 11 2 2', 'system 269 6.0 1240 11 2 2']
    for i in range(270):
        d = 100 + .016664485*(i+(1 if i>100 else 0))
        lines.append(f'frame {i} {i+1} {i} 100 200 1 1 {d:.9f} {d-.010:.9f}')
    lines.extend(['measured 240 completed 240 presented 240','visible 395 checks 400 active 1'])
    return '\n'.join(lines)


class PanelTests(unittest.TestCase):
    def test_hardware_decode(self):
        r = dict(htotal=0x08c9077f,vtotal=0x046b0437,misc=0x01800150,msa=1,plane=0x94000008,
                 stride=0x78,psr=0x00100001,psr2=0x4811,fbc=0x40000000)
        d = snap.decode(r)
        self.assertEqual(d['stride_bytes'],7680)
        self.assertEqual(d['total'],[2250,1132])
        self.assertTrue(d['pipe_six_spatial'] and d['msa_six_rgb'])
        self.assertFalse(d['fbc'] or d['psr1'] or d['psr2'])
        for mask in (0x10,0x40,0x4,0x8,0x800,1<<27):
            self.assertFalse(snap.decode(dict(r,misc=r['misc']^mask))['pipe_six_spatial'])
        self.assertTrue(snap.decode(dict(r,fbc=1<<31))['fbc'])
        self.assertFalse(snap.decode(dict(r,msa=0x21))['msa_six_rgb'])
        self.assertEqual(snap.decode(dict(r,plane=0x94001008,stride=60))['stride_bytes'],7680)

    def test_no_arbitrary_addresses(self):
        self.assertEqual(set(snap.REGISTERS.values()),
                         {0x70008,0x60400,0x60410,0x70030,0x60000,0x6000c,0x60010,0x6001c,
                          0x70180,0x70188,0x70190,0x701a4,0x60800,0x60900,0x43208})

    def test_trace_and_frame_wrap(self):
        # One four-second sample across a 32-bit PIPE_FRMCOUNT wrap.
        self.assertEqual(record.rate(dict(lo=0, hi=1, count=(1 << 32)-20),
                                     dict(lo=3999999999, hi=4000000000, count=220))['hz'], 60)
        before = dict.fromkeys(record.FIELDS, 2)
        after = dict(before, live=5, intervals=5, over1667=4, long=4, prepare=3, handoff=3)
        self.assertEqual(record.delta(before, after)['long'], 2)
        self.assertIsNone(record.delta(None, None))
        for invalid in (None, dict(after, live=1), dict(after, prepare=2), dict(after, three=5)):
            with self.assertRaises(ValueError):
                record.delta(before, invalid)

    def test_display_power_cycle(self):
        p = 'sleep allowed (-xefbsleep) | state 2 downs 0 ups 0 | last down to 1, up from 1, slept 0 ms'
        r = dict.fromkeys(snap.REGISTERS, '00000000')
        r.update(conf='c0000000', func='8a200102', msa='00000001', misc='01800150',
                 plane='94000008', htotal='08c9077f', vtotal='046b0437', source='077f0437',
                 size='0437077f', stride='00000078', vblank='046b0437')
        driver = ('profile=reference qualified=1 device=46a3 display=13\n'
                  'vendor=0dae product=15f5 bpc=6 iface=5 checksum=1 reference=1')
        a = dict(boot=123, os='26', build='test', power=p, registers=r, reads=2,
                 driver_check=driver, time='2026-01-01T00:00:00Z')
        b = dict(a, power=p.replace('downs 0 ups 0','downs 1 ups 1').replace('slept 0','slept 900'),
                 time='2026-01-01T00:00:02Z')
        self.assertEqual(snap.resume(a, b)['display_cycles'], 1)
        self.assertFalse(snap.resume(a, b)['full_system_sleep_verified'])
        with self.assertRaises(ValueError):
            snap.resume({k:v for k,v in a.items() if k != 'boot'}, b)
        # Colour can be correct with a stale or incorrectly addressed plane.
        for field, value in dict(size='02cf04ff', stride='0000003c', plane='94001008',
                                 source='04ff02cf', offset='00000001', htotal='08b8077f',
                                 vblank='046a0437', vtotal='046a0437').items():
            with self.subTest(field=field), self.assertRaises(ValueError):
                snap.resume(a, dict(b, registers=dict(r, **{field: value})))
        for invalid in (dict(b, boot=124), dict(b, power=p), dict(b, power=b['power'].replace('ups 1','ups 0')),
                        dict(b, registers=dict(r, misc='01800140')), dict(b, registers=dict(r, msa='00000021')),
                        dict(b, driver_check=driver.replace('qualified=1','qualified=0'))):
            with self.assertRaises(ValueError):
                snap.resume(a, invalid)

    def test_reject_between_trial_switches(self):
        baseline = dict(os='26', build='sample', boot=654, power='active',
                        registers={'misc':'01800150'}, time='before')
        record.same_panel(baseline, dict(baseline, time='later'))
        for change in [dict(os='27'), dict(build='other'), dict(boot=655),
                       dict(power='changed'), dict(registers={'misc':'01800140'})]:
            with self.assertRaises(ValueError):
                record.same_panel(baseline, dict(baseline, **change))

    def test_glass_and_real_resizes(self):
        expected = ('composition glass resize 1 changes 280 width_min 544 width_max 640 '
                    'reduced_transparency 0 reduced_motion 0')
        src = fixture().replace('3 layers', '3 glassresize') + '\n' + expected
        self.assertEqual(analyze.parse(src)['composition']['changes'], 280)
        for bad in ('', expected.replace('glass','material'), expected.replace('280','3'),
                    expected.replace('544','640'), expected.replace('resize 1','resize 0')):
            with self.assertRaises(ValueError):
                analyze.parse(src.replace(expected,bad))
        material = src.replace('glassresize','resize').replace('composition glass','composition material')
        self.assertEqual(analyze.parse(material)['composition']['effect'], 'material')
        still = src.replace('glassresize','glass').replace('resize 1','resize 0').replace('changes 280','changes 0')
        self.assertFalse(analyze.parse(still.replace('width_min 544','width_min 640'))['composition']['resize'])

    def test_exact_deadline_at_long_uptime(self):
        def stamp(ns):
            return f'{ns // 10**9}.{ns % 10**9:09d}'

        # Exact 16.670000 ms, using a plausible monotonic clock far from zero.
        lines = fixture().splitlines()
        for i in range(270):
            when = 12_000 * 10**9 + i * 16_670_000
            row = lines[5+i].split()
            row[8:] = [stamp(when), stamp(when - 10_000_000)]
            lines[5+i] = ' '.join(row)
        result = analyze.parse('\n'.join(lines))
        self.assertEqual(result['over_16_67'], 0)
        self.assertEqual(result['exact_16_67'], 239)
        self.assertEqual(result['request_to_screen_ms']['max'], 10)
        row[8] = stamp(when + 1)
        lines[-3] = ' '.join(row)
        result = analyze.parse('\n'.join(lines))
        self.assertEqual(result['over_16_67'], 1)
        self.assertEqual(result['exact_16_67'], 238)
        self.assertEqual(result['pacing_ms']['max'], 16.670001)
        row[8] += '1'
        lines[-3] = ' '.join(row)
        with self.assertRaises(ValueError):
            analyze.parse('\n'.join(lines))

    def test_balanced_queue_comparison(self):
        configs = record.PLANS['buffers']
        self.assertEqual(len(configs), 12)
        self.assertEqual(configs, configs[::-1])
        runs = []
        for spec in configs:
            b, scene, policy = spec.split()
            runs.append(dict(buffers=int(b), scene=scene, policy=policy, provider='one',
                             requested=240, presented=240, completed=240, period_ms=16.664485,
                             fps=40 + int(b), long_gaps=40, composition=dict(
                                 reduced_motion=False, reduced_transparency=False),
                             request_to_screen_ms=dict(p50=int(b)*20, p95=int(b)*40),
                             acquire_ms=dict(p50=int(b)*5)))
        pairs = record.buffer_pairs(runs)
        self.assertEqual([p['scene'] for p in pairs],
                         ['glass','resize','glassresize','glassresize','resize','glass'])
        self.assertTrue(all(p['delta_2_minus_3']['median_ms'] == -20 and
                            p['delta_2_minus_3']['fps'] == -1 for p in pairs))
        self.assertEqual([pairs[i]['first'] for i in (0, 5)], [2,3])
        for updates in (dict(scene='layers'), dict(provider='other'), dict(buffers=3),
                        dict(period_ms=16.70), dict(completed=239), dict(presented=239),
                        dict(composition=dict(reduced_motion=True, reduced_transparency=False))):
            with self.assertRaises(ValueError):
                record.buffer_pairs([dict(runs[0], **updates)] + runs[1:])
        with self.assertRaises(ValueError):
            record.buffer_pairs(runs[:-1])

    def test_one_missed_period(self):
        r=analyze.parse(fixture())
        self.assertEqual((r['presented'],r['intervals'],r['long_gaps'],r['two_cycles']),(240,239,1,1))
        self.assertEqual(r['pacing_ms']['max'],33.32897)
        self.assertEqual(r['desktop']['live_per_s'],60.0)
        self.assertLess(r['fps'],60)

    def test_missing_callback(self):
        lines=fixture().splitlines()
        row=lines[75].split()
        row[7:9]=['0','0']
        lines[75]=' '.join(row)
        lines[-2]=lines[-2].replace('presented 240','presented 239')
        report=analyze.parse('\n'.join(lines))
        self.assertEqual((report['intervals'],report['unconfirmed'],report['two_cycles']),(238,1,2))

    def test_bad_evidence(self):
        for src,dst in [('visible 395','visible 352'),('active 1','active 0'),
                        ('frame 101 102','frame 101 101'),('frame 79','frame 70'),
                        ('1240 11','980 11'),('period 16664485','period 8333333'),
                        ('visible 395 checks','visible 395 quiet'),('checks 400 active','checks 400 asleep'),
                        ('frame 1 2 1','frame 1 2 -1'), ('2.0 1000','2.0 -1'), ('completed 240','completed 238'),('200 1 1','nan 1 1')]:
            with self.assertRaises(ValueError):
                analyze.parse(fixture().replace(src,dst,1))


if __name__=='__main__':
    unittest.main()
