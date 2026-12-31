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
    lines = stdout.splitlines()
    if (len(lines) != 99 or lines[0] != 'frame map_ns render_ns total_ns cpu_ns checked' or
            lines[-2:] != ['PASS stream heap returned to zero', 'PASS stream used one provider']):
        raise ValueError('incomplete or unexpected viewport output')
    rows = []
    for i, line in enumerate(lines[1:-2]):
        index, mapping, render, total, cpu, pixels = map(int, line.split())
        if (i != index or min(mapping, render, cpu) <= 0 or total != mapping + render or
                pixels != 1024**2):
            raise ValueError(f'invalid sample {i}')
        rows.append((mapping, render, total, cpu))
    result = {key: distribution(col) for key, col in zip(
        ('map_ns', 'render_ns', 'total_ns', 'cpu_ns'), zip(*rows))}
    return dict(frames=len(rows), checked_pixels=len(rows) * 1024**2,
                over_60hz_budget=sum(r[2] * 60 > 10**9 for r in rows), **result)
