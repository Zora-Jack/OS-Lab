#!/usr/bin/env python3
"""Decode a QEMU script/minicom capture into throughput CSV and summary.
Requires pyte. Start capture before boot; run condition once, then exec fly &.
"""
import argparse
import csv
from pathlib import Path
import re
import sys
import time

import pyte

RECORD = re.compile(r'^PERF (\d{6}) (\d{12}) (\d{12}) (\d{10}) (\d{6})\s*$')


def extract(data):
    phase = 'no_fly'
    discard = True
    seen = set()
    samples = []

    class CaptureScreen(pyte.Screen):
        def draw(self, text):
            nonlocal phase, discard
            y = self.cursor.y
            super().draw(text)
            line = self.buffer[y]
            if y < 21 and line[0].data != 'P':
                return
            # Reading display would rebuild all 4,000 screen cells per write.
            row = ''.join(line[x].data for x in range(self.columns))
            if phase == 'no_fly' and y >= 21 and re.search(r'\bexec\s+fly\s+&', row):
                phase = 'with_fly'
                discard = True
            match = RECORD.fullmatch(row)
            if not match:
                return
            seq, count, ticks, base, end = map(int, match.groups())
            if seq != end or seq in seen or not ticks or not base:
                return
            seen.add(seq)
            if discard:
                discard = False
                return
            samples.append(dict(phase=phase, sample=seq, count=count,
                                ticks=ticks, timebase=base,
                                seconds=ticks / base,
                                items_per_second=count * base / ticks))

    screen = CaptureScreen(80, 50)
    stream = pyte.ByteStream(screen)
    for offset in range(0, len(data), 65536):
        stream.feed(data[offset:offset + 65536])
    return samples


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('--output', type=Path, default=Path('perf-results'))
    args = parser.parse_args()
    data = args.capture.read_bytes()
    if b'\x1b[' not in data:
        parser.error('Missing ANSI cursor sequences: this capture cannot reconstruct '
                     'differential screen updates. Use tools/board_capture.py for board tests; '
                     'ordinary minicom -C capture may remove these sequences.')
    print(f'Decoding {len(data) / 1048576:.1f} MiB...', file=sys.stderr, flush=True)
    started = time.monotonic()
    samples = extract(data)
    print(f'Decoded in {time.monotonic() - started:.2f}s; {len(samples)} samples.',
          file=sys.stderr, flush=True)
    if not samples:
        parser.error('No complete samples after warm-up. Capture at least 20 seconds of the new consumer.')
    args.output.mkdir(parents=True, exist_ok=True)
    with (args.output / 'samples.csv').open('w', newline='') as file:
        writer = csv.DictWriter(file, fieldnames=list(samples[0]))
        writer.writeheader()
        writer.writerows(samples)
    lines = ['Throughput: total consumed / total measured guest time.',
             'Initial window and first window after exec fly & are excluded.']
    rates = {}
    for phase in ('no_fly', 'with_fly'):
        group = [s for s in samples if s['phase'] == phase]
        if not group:
            lines.append(f'{phase}: no complete samples')
            continue
        count = sum(s['count'] for s in group)
        seconds = sum(s['seconds'] for s in group)
        rates[phase] = count / seconds
        lines.append(f'{phase}: samples={len(group)}, seconds={seconds:.3f}, '
                     f'items={count}, average={rates[phase]:.3f} items/s')
    if rates.get('no_fly') and 'with_fly' in rates:
        retained = rates['with_fly'] / rates['no_fly']
        lines.append(f'retained={retained:.2%}, decrease={1-retained:.2%}')
    report = '\n'.join(lines) + '\n'
    (args.output / 'summary.log').write_text(report)
    print(report, end='')


if __name__ == '__main__':
    main()
