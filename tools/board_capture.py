#!/usr/bin/env python3
"""Interactive raw serial capture on Linux. Exit with Ctrl-]."""
import argparse
import os
from pathlib import Path
import select
import sys
import termios
import tty


def write_all(fd, data):
    view = memoryview(data)
    while view:
        n = os.write(fd, view)
        if n <= 0:
            raise OSError('short serial/terminal write')
        view = view[n:]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--device', default='/dev/ttyUSB1')
    parser.add_argument('--baud', type=int, default=115200, choices=[9600, 19200, 38400, 57600, 115200])
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if not os.isatty(sys.stdin.fileno()) or not os.isatty(sys.stdout.fileno()):
        parser.error('Run in an interactive terminal, without pipes.')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    # Never append a new boot to an old test or overwrite a previous capture.
    with args.output.open('xb', buffering=0) as capture:
        serial = os.open(args.device, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        original_serial = None
        original_terminal = None
        try:
            # Refuse new opens while this process owns the device. Existing
            # minicom sessions must be closed before starting this tool.
            import fcntl
            fcntl.ioctl(serial, termios.TIOCEXCL)
            original_serial = termios.tcgetattr(serial)
            tty.setraw(serial, termios.TCSANOW)
            attrs = termios.tcgetattr(serial)
            attrs[2] &= ~(termios.CSIZE | termios.PARENB | termios.CSTOPB | getattr(termios, 'CRTSCTS', 0))
            attrs[2] |= termios.CS8 | termios.CREAD | termios.CLOCAL
            attrs[4] = attrs[5] = getattr(termios, f'B{args.baud}')
            termios.tcsetattr(serial, termios.TCSANOW, attrs)
            os.set_blocking(serial, True)
            print(f'Capturing raw serial to {args.output}. Exit: Ctrl-].', flush=True)
            original_terminal = termios.tcgetattr(sys.stdin.fileno())
            tty.setraw(sys.stdin.fileno(), termios.TCSANOW)
            while True:
                ready, _, _ = select.select([serial, sys.stdin.fileno()], [], [])
                if serial in ready:
                    data = os.read(serial, 65536)
                    if not data:
                        raise OSError('serial device disconnected')
                    write_all(capture.fileno(), data)
                    write_all(sys.stdout.fileno(), data)
                if sys.stdin.fileno() in ready:
                    data = os.read(sys.stdin.fileno(), 4096)
                    if not data:
                        break
                    before, sep, _ = data.partition(b'\x1d')
                    if before:
                        write_all(serial, before)
                    if sep:
                        break
        finally:
            if original_terminal is not None:
                termios.tcsetattr(sys.stdin.fileno(), termios.TCSANOW, original_terminal)
            try:
                if original_serial is not None:
                    termios.tcsetattr(serial, termios.TCSANOW, original_serial)
            finally:
                os.close(serial)
        print('\nCapture saved. Reset the board before a new test.')


if __name__ == '__main__':
    main()
