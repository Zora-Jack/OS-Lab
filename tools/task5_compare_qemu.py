#!/usr/bin/env python3
"""Compare prebuilt Task 5 images sequentially using the existing PERF parser.

Example:
  python3 tools/task5_compare_qemu.py --image single=/path/image \
      --image double=/path/image --image triple=/path/image --seconds 90
Requires pyte. Each image gets a fresh dual-core QEMU and both workload phases.
"""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import time
from types import SimpleNamespace

from perf_log import extract
from test_smp import Guest


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def collect(g, seconds, label):
    deadline = time.monotonic() + seconds
    next_update = time.monotonic() + 30
    while time.monotonic() < deadline:
        g.pump(0.1)
        if 'Assertion failed' in g.text() or 'sbadaddr:' in g.text():
            raise RuntimeError('guest exception during ' + label)
        if time.monotonic() >= next_update:
            print(f'{label}: {max(0, deadline-time.monotonic()):.0f}s remaining', flush=True)
            next_update += 30


def main():
    base = Path.home() / 'OSLab-RISC-V'
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--image', action='append', required=True, help='label=image-path')
    parser.add_argument('--seconds', type=int, default=90)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--qemu', type=Path, default=base/'qemu/riscv64-softmmu/qemu-system-riscv64')
    parser.add_argument('--uboot', type=Path, default=base/'u-boot/u-boot')
    args = parser.parse_args()
    if args.seconds < 40:
        parser.error('Use at least 40 seconds per phase.')
    images = []
    labels = set()
    for entry in args.image:
        name, path = entry.split('=', 1)
        if not name or Path(name).name != name or name in ('.', '..') or name in labels:
            parser.error('Image labels must be unique directory names.')
        labels.add(name)
        path = Path(path).resolve()
        if not path.is_file():
            parser.error(f'Image not found: {path}')
        if (args.output/name).exists():
            parser.error(f'Refusing to overwrite {args.output/name}')
        images.append((name, path))
    args.output.mkdir(parents=True, exist_ok=True)
    results = {}
    for name, path in images:
        print(f'RUN {name}: {path}', flush=True)
        settings = SimpleNamespace(output=args.output, image=path, qemu=args.qemu, uboot=args.uboot)
        g = Guest(settings, name)
        result = {'image': str(path), 'image_sha256': digest(path),
                  'phase_capture_seconds': args.seconds, 'cpus': 2,
                  'qemu_sha256': digest(args.qemu), 'uboot_sha256': digest(args.uboot)}
        try:
            g.boot()
            g.command('exec condition &')
            collect(g, args.seconds, name + '/no_fly')
            g.save('no-fly')
            g.command('exec fly &')
            collect(g, args.seconds, name + '/with_fly')
            g.save('with-fly')
            result['fly_visible'] = '~~~~~' in g.text()
            if not result['fly_visible']:
                raise RuntimeError('Airplane not visible after exec fly &')
        finally:
            g.close()
        samples = extract((args.output/name/'serial.log').read_bytes())
        if not samples:
            raise RuntimeError('No complete PERF samples for ' + name)
        with (args.output/name/'samples.csv').open('w', newline='') as f:
            writer = csv.DictWriter(f, fieldnames=list(samples[0]))
            writer.writeheader()
            writer.writerows(samples)
        for phase in ('no_fly', 'with_fly'):
            group = [s for s in samples if s['phase'] == phase]
            if len(group) < 2:
                raise RuntimeError(f'Too few complete samples: {name}/{phase}')
            seconds = sum(s['seconds'] for s in group)
            count = sum(s['count'] for s in group)
            result[phase] = {'samples': len(group), 'seconds': seconds, 'items': count,
                             'items_per_second': count / seconds}
        result['retained'] = result['with_fly']['items_per_second'] / result['no_fly']['items_per_second']
        result['decrease'] = 1 - result['retained']
        results[name] = result
        (args.output/'results.json').write_text(json.dumps(results, indent=2)+'\n')
        print(json.dumps({name: result}, indent=2), flush=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
