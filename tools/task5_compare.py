#!/usr/bin/env python3
"""Fixed-revision Task 5 build, QEMU/board capture and three-way reporting.
See task5_compare.md. No deployment or disk-writing command is performed.
"""
import argparse
import csv
import hashlib
import io
import json
import os
from pathlib import Path
import re
import select
import statistics
import subprocess
import sys
import tarfile
import time

REPO = Path(__file__).resolve().parents[1]
MODES = ('single', 'double', 'triple')
SOURCES = ('Makefile', 'riscv.lds', 'arch', 'drivers', 'include', 'init',
           'kernel', 'libs', 'test', 'tiny_libc', 'tools')
RECORD = re.compile(r'^PERF (\d{6}) (\d{12}) (\d{12}) (\d{10}) (\d{6})\s*$')


def digest(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as f:
        for block in iter(lambda: f.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def save_json(path, value):
    Path(path).write_text(json.dumps(value, indent=2, ensure_ascii=False) + '\n')


def git(*args):
    return subprocess.check_output(['git', '-C', str(REPO), *args])


def build(args):
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    manifest = {'schema': 1, 'cpus': 2, 'modes': {}}
    for mode in MODES:
        ref = args.triple_ref if mode == 'triple' else args.base_ref
        commit = git('rev-parse', '--verify', ref + '^{commit}').decode().strip()
        dest = root / mode
        source = dest / 'source'
        source.mkdir(parents=True)
        archive = git('archive', commit, '--', *SOURCES)
        # Extract only regular files/directories; never follow archive links.
        with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
            for member in tar:
                target = source / member.name
                if not target.resolve().is_relative_to(source.resolve()):
                    raise ValueError('Unsafe archive path: ' + member.name)
                if member.isdir():
                    target.mkdir(parents=True, exist_ok=True)
                elif member.isfile():
                    target.parent.mkdir(parents=True, exist_ok=True)
                    with tar.extractfile(member) as src, target.open('wb') as out:
                        out.write(src.read())
                    target.chmod(member.mode & 0o777)
                else:
                    raise ValueError('Unsupported archive entry: ' + member.name)
        timer = [s.strip() for s in (source/'include/os/time.h').read_text().splitlines()
                 if re.match(r'#define\s+TIMER_', s)]
        for name in ('producer', 'consumer'):
            text = (source/f'test/test_project3/{name}.c').read_text()
            if not re.search(r'^#define\s+PERF_DIAG\s+0\s*$', text, re.M):
                raise ValueError(f'{mode}: {name} must have PERF_DIAG=0')
        lock_mode = 'biglock' if mode == 'single' else 'split'
        cmd = ['make', '-j1', '-B', 'image', 'MODE=qemu',
               'DIR_BUILD=build-compare', f'LOCK_MODE={lock_mode}']
        print(f'Building {mode} from {commit}; log: {dest / "build.log"}', flush=True)
        with (dest/'build.log').open('wb') as log:
            subprocess.run(cmd, cwd=source, stdout=log, stderr=subprocess.STDOUT, check=True)
        images = {}
        for name in ('image', 'kernel_image', 'app_image'):
            p = source/'build-compare'/name
            images[name] = {'path': str(p), 'sha256': digest(p)}
        manifest['modes'][mode] = {'commit': commit, 'lock_mode': lock_mode,
                                   'timer': timer, 'command': cmd, 'images': images}
        save_json(dest/'manifest.json', manifest['modes'][mode])
    entries = list(manifest['modes'].values())
    if len({x['images']['app_image']['sha256'] for x in entries}) != 1:
        raise ValueError('Application images differ; keep build logs and investigate. No usable manifest published.')
    if any(x['timer'] != entries[0]['timer'] for x in entries):
        raise ValueError('Timer definitions differ; no usable manifest published.')
    manifest['identical_app_images'] = True
    save_json(root/'manifest.json', manifest)
    print('Build complete. Manifest:', root/'manifest.json')


def load_manifest(path):
    data = json.loads(path.read_text())
    if set(data['modes']) != set(MODES) or not data.get('identical_app_images'):
        raise ValueError('Expected a completed three-mode build manifest')
    for entry in data['modes'].values():
        for img in entry['images'].values():
            if digest(img['path']) != img['sha256']:
                raise ValueError('Image changed since build: ' + img['path'])
    return data


def make_screen():
    import pyte

    class Capture(pyte.Screen):
        def __init__(self):
            super().__init__(80, 50)
            self.phase = None
            self.discard = True
            self.last = None
            self.base = None
            self.samples = []
            self.warnings = []
            self.error = None
            self.fly_seen = False

        def draw(self, text):
            y = self.cursor.y
            super().draw(text)
            line = self.buffer[y]
            row = ''.join(line[x].data for x in range(self.columns))
            if self.phase == 'with_fly' and '~~~~~' in row:
                self.fly_seen = True
            if re.search(r'Assertion failed|assertion failed|sbadaddr:|Failed to start task|Unknown command', row):
                self.error = row.strip()
            match = RECORD.fullmatch(row)
            if not match or self.phase is None:
                return
            seq, count, ticks, base, end = map(int, match.groups())
            if seq != end or seq == self.last:
                return
            if self.last is not None and seq != self.last + 1:
                self.error = f'PERF sequence gap/reset: {self.last} -> {seq}'
                return
            if not count or not ticks or not base or (self.base and base != self.base):
                self.error = 'Invalid PERF count, ticks or timebase'
                return
            seconds = ticks / base
            if seconds < 9.9:
                self.error = f'Unexpected short PERF window: {seconds}'
                return
            self.last, self.base = seq, base
            if self.discard:
                self.discard = False
                return
            if seconds > 15:
                self.warnings.append(f'{self.phase} window {seq}: {seconds:.3f}s; retained in statistics')
            self.samples.append(dict(phase=self.phase, sample=seq, count=count,
                                     ticks=ticks, timebase=base, seconds=seconds,
                                     items_per_second=count / seconds))

    screen = Capture()
    return screen, pyte.ByteStream(screen)


class Session:
    def __init__(self, directory, args, image=None):
        self.directory, self.args = directory, args
        self.screen, self.stream = make_screen()
        self.raw = b''
        self.events = []
        self.start = time.monotonic()
        self.process = None
        self.fd = None
        self.old_serial = None
        self.log = (directory/'serial.log').open('xb')
        try:
            if image is not None:
                cmd = [str(args.qemu), '-machine', 'virt', '-m', '256M', '-smp', '2',
                       '-kernel', str(args.uboot), '-bios', 'none', '-nographic',
                       '-monitor', 'none', '-serial', 'stdio',
                       '-D', str(directory/'qemu.log'), '-d', 'oslab',
                       '-drive', f'if=none,format=raw,id=image,file={image},snapshot=on',
                       '-device', 'virtio-blk-device,drive=image']
                self.process = subprocess.Popen(cmd, stdin=subprocess.PIPE,
                                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                self.fd = self.process.stdout.fileno()
                self.event('qemu_start', command=cmd)
            else:
                import fcntl
                import termios
                import tty
                self.fd = os.open(args.port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
                fcntl.ioctl(self.fd, termios.TIOCEXCL)
                self.old_serial = termios.tcgetattr(self.fd)
                tty.setraw(self.fd)
                attr = termios.tcgetattr(self.fd)
                attr[2] &= ~(termios.CSIZE | termios.PARENB | termios.CSTOPB | getattr(termios, 'CRTSCTS', 0))
                attr[2] |= termios.CS8 | termios.CREAD | termios.CLOCAL
                attr[4] = attr[5] = termios.B115200
                termios.tcsetattr(self.fd, termios.TCSANOW, attr)
                termios.tcflush(self.fd, termios.TCIFLUSH)
                os.set_blocking(self.fd, True)
                self.event('serial_open', port=args.port, baud=115200)
                print('Serial ready. Reset board now; waiting for fresh U-Boot prompt.', flush=True)
        except BaseException:
            self.close()
            raise

    def event(self, kind, **data):
        self.events.append({'host_elapsed': time.monotonic()-self.start, 'event': kind, **data})
        save_json(self.directory/'events.json', self.events)

    def text(self):
        return '\n'.join(self.screen.display)

    def pump(self, timeout=0.1):
        if select.select([self.fd], [], [], timeout)[0]:
            data = os.read(self.fd, 65536)
            if not data:
                raise RuntimeError('QEMU or serial connection ended')
            self.log.write(data)
            self.log.flush()
            self.raw = (self.raw + data)[-262144:]
            self.stream.feed(data)
        if self.screen.error:
            raise RuntimeError(self.screen.error)

    def wait(self, predicate, timeout, label):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.pump()
            if predicate():
                return
        raise TimeoutError(label)

    def send(self, command):
        self.event('send', command=command)
        for byte in (command+'\r').encode():
            if self.process:
                self.process.stdin.write(bytes([byte]))
                self.process.stdin.flush()
            else:
                os.write(self.fd, bytes([byte]))
            self.pump(0.01)

    def boot(self):
        self.wait(lambda: b'=> ' in self.raw, self.args.boot_timeout, 'fresh U-Boot prompt')
        if self.process:
            self.raw = b''
            self.send('virtio read 50200000 0 2')
            self.wait(lambda: b'blocks read: OK' in self.raw and b'=> ' in self.raw,
                      30, 'virtio boot sector read')
        self.send('loadbootm')
        self.wait(lambda: '> root@UCAS_OS:' in self.text(), 60, 'OS shell')
        self.event('shell_ready')
        (self.directory/'boot.txt').write_text(self.text())

    def collect(self, phase, command):
        self.screen.phase = phase
        self.screen.discard = True
        self.event('phase_start', phase=phase)
        self.send(command)
        last_count = -1
        def enough():
            nonlocal last_count
            n = sum(s['phase'] == phase for s in self.screen.samples)
            if n != last_count:
                print(f'{self.directory.name}/{phase}: {n}/{self.args.samples} windows', flush=True)
                last_count = n
            return n >= self.args.samples and (phase != 'with_fly' or self.screen.fly_seen)
        self.wait(enough, self.args.phase_timeout, phase+' sampling / airplane visibility')
        self.event('phase_complete', phase=phase)
        (self.directory/(phase+'.txt')).write_text(self.text())

    def close(self):
        (self.directory/'final.txt').write_text(self.text())
        if self.process:
            if self.process.poll() is None:
                self.process.terminate()
                try:
                    self.process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    self.process.kill()
                    self.process.wait()
            self.process.stdin.close()
            self.process.stdout.close()
        elif self.fd is not None:
            import termios
            try:
                if self.old_serial is not None:
                    termios.tcsetattr(self.fd, termios.TCSANOW, self.old_serial)
            finally:
                os.close(self.fd)
        self.log.close()


def measure(args, manifest, mode, round_number, environment):
    directory = args.output.resolve()/environment/f'round-{round_number:02d}'/mode
    directory.mkdir(parents=True, exist_ok=False)
    result = {'environment': environment, 'mode': mode, 'round': round_number,
              'status': 'failed', 'build': manifest['modes'][mode],
              'requested_windows': args.samples, 'phase_timeout': args.phase_timeout,
              'boot_timeout': args.boot_timeout}
    if environment == 'qemu':
        result['qemu_sha256'] = digest(args.qemu)
        result['uboot_sha256'] = digest(args.uboot)
    else:
        result['deployment_note'] = args.deployment_note
        result['identity_verification'] = 'operator deployment record; not attested by guest'
    save_json(directory/'result.json', result)
    session = None
    try:
        image = result['build']['images']['image']['path'] if environment == 'qemu' else None
        session = Session(directory, args, image)
        session.boot()
        session.collect('no_fly', 'exec condition &')
        session.collect('with_fly', 'exec fly &')
        samples = session.screen.samples
        result['warnings'] = session.screen.warnings
        for phase in ('no_fly', 'with_fly'):
            group = [s for s in samples if s['phase'] == phase]
            seconds = sum(s['seconds'] for s in group)
            count = sum(s['count'] for s in group)
            result[phase] = {'windows': len(group), 'seconds': seconds,
                             'count': count, 'items_per_second': count/seconds}
        result['retained'] = result['with_fly']['items_per_second']/result['no_fly']['items_per_second']
        result['decrease'] = 1-result['retained']
        result['performance_threshold_met'] = result['decrease'] <= .5 if mode != 'single' else None
        result['status'] = 'ok_with_warnings' if result['warnings'] else 'ok'
    except BaseException as exc:
        result['error'] = f'{type(exc).__name__}: {exc}'
        raise
    finally:
        try:
            if session:
                samples = session.screen.samples
                with (directory/'samples.csv').open('w', newline='') as f:
                    writer = csv.DictWriter(f, fieldnames=['phase','sample','count','ticks','timebase','seconds','items_per_second'])
                    writer.writeheader()
                    writer.writerows(samples)
                result['warnings'] = session.screen.warnings
                session.close()
        finally:
            save_json(directory/'result.json', result)
    print(f'{environment}/{mode}: decrease={result["decrease"]:.2%}', flush=True)


def report(args):
    rows = []
    for path in sorted(args.output.resolve().glob('*/round-*/*/result.json')):
        r = json.loads(path.read_text())
        rows.append(r)
    if not rows:
        raise ValueError('No result.json files found')
    lines = ['# Task 5 three-way comparison', '',
             'Historical implementation comparison; not a lock-count-only experiment.', '',
             '| Environment | Mode | Round | Status | No fly items/s | With fly items/s | Decrease |',
             '|---|---|---:|---|---:|---:|---:|']
    def rate(r, phase):
        return r.get(phase, {}).get('items_per_second')
    for r in rows:
        a, b = rate(r, 'no_fly'), rate(r, 'with_fly')
        values = [r['environment'], r['mode'], str(r['round']), r['status'],
                  f'{a:.3f}' if a is not None else '-', f'{b:.3f}' if b is not None else '-',
                  f'{r["decrease"]:.2%}' if 'decrease' in r else '-']
        lines.append('| '+' | '.join(values)+' |')
    lines += ['', '## Per-environment medians and ranges', '']
    for env in ('qemu', 'board'):
        for mode in MODES:
            group = [r for r in rows if r['environment']==env and r['mode']==mode and r['status']=='ok']
            if not group:
                lines.append(f'- {env}/{mode}: no clean successful rounds.')
                continue
            fingerprints = {json.dumps({
                'build': r['build'], 'requested_windows': r['requested_windows'],
                'phase_timeout': r['phase_timeout'], 'boot_timeout': r['boot_timeout'],
                'qemu': r.get('qemu_sha256'), 'uboot': r.get('uboot_sha256')
            }, sort_keys=True) for r in group}
            if len(fingerprints) != 1:
                lines.append(f'- {env}/{mode}: differing builds, tools or sampling parameters; refusing aggregate.')
                continue
            parts = []
            for label in ('no_fly','with_fly','decrease'):
                vals = [r[label] if label=='decrease' else rate(r,label) for r in group]
                parts.append(f'{label}: median={statistics.median(vals):.6f}, range=[{min(vals):.6f}, {max(vals):.6f}]')
            lines.append(f'- {env}/{mode}: n={len(group)}; '+'; '.join(parts))
    lines += ['', 'Warning rounds are shown but excluded from aggregates pending manual review.',
              'No throughput result proves synchronization correctness. Inspect result.json warnings/errors and raw logs.', '']
    (args.output/'report.md').write_text('\n'.join(lines))
    save_json(args.output/'results.json', rows)
    with (args.output/'results.csv').open('w', newline='') as f:
        fields = ['environment', 'mode', 'round', 'status', 'no_fly', 'with_fly', 'retained', 'decrease', 'error']
        writer = csv.DictWriter(f, fieldnames=fields)
        writer.writeheader()
        for r in rows:
            row = {k: r.get(k, '') for k in fields}
            row['no_fly'] = rate(r, 'no_fly')
            row['with_fly'] = rate(r, 'with_fly')
            writer.writerow(row)
    print('Report:', args.output/'report.md')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='action', required=True)
    b = sub.add_parser('build', help='Export fixed commits and build; never changes checkout')
    b.add_argument('--output', type=Path, required=True)
    b.add_argument('--base-ref', default='404896a')
    b.add_argument('--triple-ref', default='94ba55f')
    for action in ('qemu','board'):
        p = sub.add_parser(action)
        p.add_argument('--manifest', type=Path, required=True)
        p.add_argument('--output', type=Path, required=True)
        p.add_argument('--samples', type=int, default=8)
        p.add_argument('--phase-timeout', type=int, default=300)
        p.add_argument('--boot-timeout', type=int, default=120)
        if action == 'qemu':
            base = Path.home()/'OSLab-RISC-V'
            p.add_argument('--qemu', type=Path, default=base/'qemu/riscv64-softmmu/qemu-system-riscv64')
            p.add_argument('--uboot', type=Path, default=base/'u-boot/u-boot')
            p.add_argument('--rounds', type=int, default=3)
        else:
            p.add_argument('--port', required=True)
            p.add_argument('--mode', choices=MODES, required=True)
            p.add_argument('--round', type=int, required=True)
            p.add_argument('--deployment-note', required=True, help='Operator record identifying deployed image pair')
    r = sub.add_parser('report')
    r.add_argument('--output', type=Path, required=True, help='Existing experiment directory')
    args = parser.parse_args()
    try:
        if args.action == 'build':
            build(args)
        elif args.action == 'report':
            report(args)
        else:
            if args.samples < 2 or args.phase_timeout <= 0 or args.boot_timeout <= 0:
                parser.error('Use at least two windows and positive timeouts')
            if (args.action=='qemu' and args.rounds<1) or (args.action=='board' and args.round<1):
                parser.error('Round count/number must be positive')
            manifest = load_manifest(args.manifest)
            if args.action == 'qemu':
                for n in range(1, args.rounds+1):
                    offset = (n-1) % 3
                    for mode in MODES[offset:]+MODES[:offset]:
                        measure(args, manifest, mode, n, 'qemu')
            else:
                measure(args, manifest, args.mode, args.round, 'board')
            report(args)
    except (Exception, KeyboardInterrupt) as exc:
        print(f'ERROR: {exc}. Existing logs are preserved; do not overwrite failed runs.', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
