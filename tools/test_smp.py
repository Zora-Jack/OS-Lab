#!/usr/bin/env python3
"""QEMU SMP regression for Project 3. Requires: pip install pyte.

Build first: make elf image DIR_BUILD=/tmp/p3-smp-build
Run: python3 tools/test_smp.py --image /tmp/p3-smp-build/image
Each case uses a fresh QEMU. No guest kill or kernel instrumentation is used.
"""
import argparse
import json
import os
from pathlib import Path
import re
import select
import statistics
import subprocess
import time

import pyte


class Guest:
    def __init__(self, args, name):
        self.directory = args.output / name
        self.directory.mkdir(parents=True, exist_ok=True)
        self.log = (self.directory / 'serial.log').open('wb')
        self.screen = pyte.Screen(80, 50)
        self.stream = pyte.ByteStream(self.screen)
        self.raw = b''
        self.process = subprocess.Popen([
            str(args.qemu), '-machine', 'virt', '-m', '256M', '-smp', '2',
            '-kernel', str(args.uboot), '-bios', 'none', '-nographic',
            '-D', str(self.directory / 'qemu.log'), '-d', 'oslab',
            '-monitor', 'none', '-serial', 'stdio',
            '-drive', f'if=none,format=raw,id=image,file={args.image},snapshot=on',
            '-device', 'virtio-blk-device,drive=image',
        ], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def pump(self, seconds=0.1):
        ready, _, _ = select.select([self.process.stdout], [], [], seconds)
        if ready:
            data = os.read(self.process.stdout.fileno(), 65536)
            if not data:
                raise RuntimeError(f'QEMU exited: {self.process.poll()}')
            self.log.write(data)
            self.log.flush()
            self.raw = (self.raw + data)[-262144:]
            self.stream.feed(data)

    def text(self):
        return '\n'.join(self.screen.display)

    def save(self, name):
        (self.directory / f'{name}.txt').write_text(self.text())

    def wait(self, predicate, timeout, label):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.pump()
            if predicate():
                return
            if re.search(r'Assertion failed|assertion failed|sbadaddr:', self.text()):
                raise RuntimeError(f'guest exception during {label}')
        self.save('timeout')
        raise TimeoutError(label)

    def send(self, command):
        for byte in (command + '\r').encode():
            self.process.stdin.write(bytes([byte]))
            self.process.stdin.flush()
            self.pump(0.01)

    def boot(self):
        self.wait(lambda: b'=> ' in self.raw, 45, 'U-Boot prompt')
        # Explicitly load the boot sectors; do not depend on saved bootcmd.
        self.raw = b''
        self.send('virtio read 50200000 0 2')
        self.wait(lambda: b'blocks read: OK' in self.raw and b'=> ' in self.raw,
                  15, 'boot sector read')
        self.send('loadbootm')
        self.wait(self.prompt, 20, 'OS shell')
        self.save('boot')

    def prompt(self):
        return any(re.fullmatch(r'\s*> root@UCAS_OS:\s*', row)
                   for row in self.screen.display[21:])

    def command(self, command):
        self.send(command)
        self.wait(self.prompt, 15, 'shell after ' + command)

    def clear(self):
        self.command('clear')
        self.raw = b''

    def close(self):
        self.save('final')
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        self.log.close()


def multicore(g, args):
    samples = []
    # Each run creates a parent and 3 children; 10 runs exceed 16 PCB slots.
    for i in range(args.runs):
        g.clear()
        g.send('exec multicore')
        def complete():
            text = g.text()
            return (re.search(r'single core:\s*(\d+) ticks, result =\s*(\d+)', text)
                    and re.search(r'multi core:\s*(\d+) ticks, result =\s*(\d+)', text)
                    and g.prompt())
        g.wait(complete, 25, f'multicore round {i + 1}')
        a = re.search(r'single core:\s*(\d+) ticks, result =\s*(\d+)', g.text())
        b = re.search(r'multi core:\s*(\d+) ticks, result =\s*(\d+)', g.text())
        expected = (4999999 * 5000000 // 2) % 1000007
        assert int(a[2]) == int(b[2]) == expected, 'incorrect arithmetic result'
        assert int(a[1]) > 0 and int(b[1]) > 0, 'invalid timing'
        samples.append(dict(single=int(a[1]), multi=int(b[1]), speedup=int(a[1])/int(b[1])))
        g.save(f'round-{i + 1:02}')
        print(f'multicore {i + 1}/{args.runs}: {samples[-1]}', flush=True)
    g.clear()
    g.command('ps')
    g.save('ps-after-reuse')
    return {'samples': samples, 'median_speedup': statistics.median(x['speedup'] for x in samples),
            'created_processes': args.runs * 4,
            'scope': 'Repeated creation/exit and PCB reuse; does not prove stack addresses are reused.'}


def barrier(g, args):
    g.clear()
    g.send('exec barrier')
    g.wait(lambda: all('Exited barrier (9)' in row for row in g.screen.display[:3])
           and g.prompt(), 65, 'three barrier workers finish round 9 and parent exits')
    g.save('barrier-complete')
    return {'workers': 3, 'rounds_per_worker': 10}


def condition(g, args):
    g.clear()
    g.command('exec condition &')
    def complete():
        rows = g.screen.display
        p = re.search(r'Total produced (\d+) products', rows[0])
        counts = [re.search(r'Total consumed (\d+) products', row) for row in rows[1:4]]
        return p and int(p[1]) == 30 and all(counts) and sum(int(x[1]) for x in counts) == 30
    g.wait(complete, 80, '30 produced products consumed by three consumers')
    g.save('condition-balanced')
    g.command('ps')
    return {'produced': 30, 'consumed': 30, 'scope': 'Consumers intentionally remain blocked after producer finishes.'}


def mailbox(g, args):
    g.clear()
    g.command('exec mbox_server &')
    g.command('exec mbox_client &')
    g.command('exec mbox_client &')
    observed = []
    deadline = time.monotonic() + args.mailbox_seconds
    while time.monotonic() < deadline:
        g.pump()
        m = re.search(r'correctBytes:\s*(\d+), errorBytes:\s*(\d+)', g.text())
        if m:
            good, bad = map(int, m.groups())
            assert bad == 0, f'mailbox checksum errorBytes={bad}'
            # Terminal redraw can expose partially replaced digits; keep progress milestones.
            if not observed or good > observed[-1]:
                observed.append(good)
    assert len(observed) >= 3 and observed[-1] > observed[0], 'mailbox made insufficient progress'
    g.save('mailbox-progress')
    g.command('ps')
    return {'correct_bytes_samples': observed, 'error_bytes': 0,
            'observation_seconds': args.mailbox_seconds}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    base = Path.home() / 'OSLab-RISC-V'
    parser.add_argument('--image', type=Path, default=Path('build/image'))
    parser.add_argument('--qemu', type=Path, default=base/'qemu/riscv64-softmmu/qemu-system-riscv64')
    parser.add_argument('--uboot', type=Path, default=base/'u-boot/u-boot')
    parser.add_argument('--output', type=Path, default=Path('/tmp/p3-smp-tests')/time.strftime('%Y%m%d-%H%M%S'))
    parser.add_argument('--runs', type=int, default=10)
    parser.add_argument('--mailbox-seconds', type=int, default=25)
    parser.add_argument('--cases', nargs='+', choices=['multicore','barrier','condition','mailbox'],
                        default=['multicore','barrier','condition','mailbox'])
    args = parser.parse_args()
    if args.runs < 1 or args.mailbox_seconds < 1:
        parser.error('runs and mailbox-seconds must be positive')
    args.image = args.image.resolve()
    for path in [args.image, args.qemu, args.uboot]:
        if not path.is_file():
            parser.error(f'file not found: {path}')
    args.output.mkdir(parents=True, exist_ok=True)
    results = {}
    for name in args.cases:
        print(f'RUN {name}', flush=True)
        g = None
        try:
            g = Guest(args, name)
            g.boot()
            result = globals()[name](g, args)
            results[name] = {'status': 'PASS', **result}
        except Exception as exc:
            results[name] = {'status': 'FAIL', 'error': f'{type(exc).__name__}: {exc}'}
        finally:
            if g is not None:
                g.close()
        print(f'{name}: {results[name]}', flush=True)
        (args.output/'results.json').write_text(json.dumps(results, indent=2))
    print(f'Artifacts: {args.output}', flush=True)
    return int(any(x['status'] != 'PASS' for x in results.values()))


if __name__ == '__main__':
    raise SystemExit(main())
