#!/usr/bin/env python3
"""Summarize CPU-side Present intervals from a capture-free runtime window."""
import argparse
import csv
import json
import math
from pathlib import Path
import statistics


def summarize(path, start=0.0, end=math.inf, device=None, thread=None):
    intervals, present = [], []
    failures, streams = {}, set()
    with path.open(newline='') as stream:
        # Native records have no embedded newlines. A killed process can leave
        # numeric-looking device/thread fragments; never accept that last row.
        reader = csv.DictReader(line for line in stream if line.endswith('\n'))
        modern = bool({'device', 'thread'} & set(reader.fieldnames or ()))
        for row in reader:
            if modern and (not row.get('device') or not row.get('thread')):
                continue
            # A forcibly bounded process can leave an incomplete final record.
            try:
                time = float(row['time_s'])
                interval = float(row['interval_ms'])
                duration = float(row['present_ms'])
                result = int(row['hresult'], 16)
                row_device = int(row['device'], 0) if row.get('device') else None
                row_thread = int(row['thread'], 0) if row.get('thread') else None
            except (ValueError, TypeError, KeyError):
                continue
            if not start <= time <= end or not math.isfinite(interval) or not math.isfinite(duration) or duration < 0:
                continue
            if (device is not None and row_device != device) or (thread is not None and row_thread != thread):
                continue
            streams.add((row_device, row_thread))
            if result & 0x80000000:
                key = f'{result:08X}'
                failures[key] = failures.get(key, 0) + 1
            if interval <= 0:
                continue
            # Include complete intervals inside the selected scene window. A
            # loading pause ending just after --start belongs to the previous
            # scene, even though its current Present timestamp is in range.
            if start > 0 and time - interval / 1000 < start:
                continue
            intervals.append(interval)
            present.append(duration)
    if len(streams) > 1:
        available = ', '.join(f'device={d:#x}/thread={t}' if d is not None else 'legacy/unknown' for d,t in sorted(streams, key=str))
        raise ValueError(f'Multiple Present streams; select one with --device/--thread ({available})')
    if not intervals:
        raise ValueError('No complete frame intervals in the selected time window')
    ordered = sorted(intervals)
    percentile = lambda p: ordered[max(0, math.ceil(p * len(ordered)) - 1)]
    worst = ordered[-max(1, math.ceil(len(ordered) * .01)):]
    return {
        'source': str(path), 'start_s': start, 'end_s': end if math.isfinite(end) else None,
        'device': f'0x{next(iter(streams))[0]:08X}' if streams and next(iter(streams))[0] is not None else None,
        'thread': next(iter(streams))[1] if streams else None,
        'frames': len(intervals), 'interval_duration_s': sum(intervals) / 1000,
        'average_fps': 1000 / statistics.mean(intervals),
        'one_percent_low_fps': 1000 / statistics.mean(worst),
        'median_ms': statistics.median(intervals), 'p95_ms': percentile(.95),
        'p99_ms': percentile(.99), 'maximum_ms': max(intervals),
        'over_16_7_ms': sum(t > 1000 / 60 for t in intervals),
        'over_33_3_ms': sum(t > 1000 / 30 for t in intervals),
        'mean_present_ms': statistics.mean(present), 'failed_presents': failures,
        'measurement': 'Application Present intervals; GPU completion and scanout are not measured',
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('csv', type=Path)
    parser.add_argument('--start', type=float, default=0)
    parser.add_argument('--end', type=float, default=math.inf)
    parser.add_argument('--device', type=lambda s: int(s, 0), help='Present device proxy, e.g. 0x02090000')
    parser.add_argument('--thread', type=lambda s: int(s, 0), help='guest thread ID')
    args = parser.parse_args()
    if args.start < 0 or args.end <= args.start:
        parser.error('Expected 0 <= start < end')
    try:
        print(json.dumps(summarize(args.csv, args.start, args.end, args.device, args.thread), indent=2))
    except (OSError, ValueError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    main()
