# SPDX-License-Identifier: BSD-2-Clause
"""Validate every sample before summarizing timings. No hardware speed gate."""
from statistics import median


def distribution(samples):
    values = sorted(samples)

    def rank(p):
        return values[(p * len(values) + 99) // 100 - 1]
    return dict(median=median(values), p95=rank(95), p99=rank(99),
                max=values[-1], sum=sum(values))


def summarize(stdout):
    return _timings(stdout, 'frame map_ns render_ns total_ns cpu_ns checked',
                    ['PASS stream heap returned to zero', 'PASS stream used one provider'],
                    1024**2)


def summarize_tileflow(stdout):
    return _timings(stdout, 'frame encode_ns submit_ns total_ns cpu_ns checked',
                    ['PASS tile stream used one provider'], 1280 * 720)


def _timings(stdout, header, footer, count):
    lines = stdout.splitlines()
    if (len(lines) != 97 + len(footer) or lines[0] != header or lines[-len(footer):] != footer):
        raise ValueError('incomplete or unexpected viewport output')
    rows = []
    for i, line in enumerate(lines[1:-len(footer)]):
        index, first, second, total, cpu, pixels = map(int, line.split())
        if (i != index or min(first, second, cpu) <= 0 or total != first + second or
                pixels != count):
            raise ValueError(f'invalid sample {i}')
        rows.append((first, second, total, cpu))
    result = {key: distribution(col) for key, col in zip(header.split()[1:-1], zip(*rows))}
    return dict(frames=len(rows), checked_pixels=len(rows) * count,
                over_60hz_budget=sum(r[2] * 60 > 10**9 for r in rows), **result)


def summarize_cadence(stdout):
    lines = stdout.splitlines()
    if len(lines) != 114 or lines[-1] != 'PASS cadence used one provider':
        raise ValueError('incomplete cadence or unexpected output')
    period, value, scale = lines[0].split()
    value, scale = int(value), int(scale)
    if period != 'period' or min(value, scale) <= 0:
        raise ValueError('invalid display period')
    frames, requests, calls, latency = [], [], [], []
    skipped = 0
    for i, line in enumerate(lines[1:97]):
        name, *fields = line.split()
        index, ticks, delay, work, call, pixels = map(int, fields)
        if (name != 'frame' or index != i or ticks < 1 or delay < 0 or work <= 0 or
                not 0 <= call < work or bool(call) != (i % 6 == 0) or pixels != 512**2):
            raise ValueError(f'invalid frame {i}')
        frames.append(delay + work)
        skipped += ticks - 1
        if call:
            calls.append(call)
            requests.append(delay + work)
    for i, line in enumerate(lines[97:-1]):
        name, *fields = line.split()
        index, elapsed, pixels = map(int, fields)
        if name != 'library' or index != i or elapsed <= 0 or pixels != 512**2:
            raise ValueError(f'invalid library {i}')
        latency.append(elapsed)
    return dict(frames=len(frames), requests=len(calls), period=[value, scale],
                checked_pixels=(len(frames) + len(latency)) * 512**2,
                over_budget=sum(t * scale > value * 10**9 for t in frames),
                tick_gaps=skipped, frame_ns=distribution(frames), request_frame_ns=distribution(requests),
                caller_ns=distribution(calls), completion_ns=distribution(latency))
