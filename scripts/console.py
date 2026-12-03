#!/usr/bin/env python3
"""Talk to the dongle's USB debug console.

  console.py                 interactive: type a command + Enter (try "help"); Ctrl-C quits
  console.py -t 10           print output for 10 seconds, then exit
  console.py -t 3 -c status  send a command, print output for 3 s

Linux only. To change settings (Windows or Linux) use dongle_config.py.
"""
import argparse
import glob
import os
import select
import sys
import termios
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from flash import DONGLE_IDS, usb_ids_for_tty  # noqa: E402


def find_port():
    for dev in sorted(glob.glob("/dev/ttyACM*")):
        if usb_ids_for_tty(os.path.basename(dev)) in DONGLE_IDS:
            return dev
    return None


def open_port(dev):
    fd = os.open(dev, os.O_RDWR | os.O_NOCTTY)
    attrs = termios.tcgetattr(fd)
    attrs[0] = 0                     # iflag
    attrs[1] = 0                     # oflag
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL | termios.HUPCL  # HUPCL: drop DTR on close
    attrs[3] = 0                     # lflag (raw)
    attrs[4] = attrs[5] = termios.B115200   # never 1200: that reboots to the bootloader
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    return fd


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-t", "--time", type=float, help="seconds to listen, then exit")
    ap.add_argument("-c", "--command", default="", help="command characters to send first")
    ap.add_argument("-w", "--wait", type=float, default=10, help="seconds to wait for the port")
    args = ap.parse_args()

    deadline = time.time() + args.wait
    dev = find_port()
    while not dev and time.time() < deadline:
        time.sleep(0.2)
        dev = find_port()
    if not dev:
        sys.exit("Dongle console not found")

    fd = open_port(dev)
    print(f"[connected to {dev}]", file=sys.stderr)
    if args.command:
        time.sleep(0.2)
        os.write(fd, args.command.encode() + b"\r\n")

    interactive = args.time is None and sys.stdin.isatty()
    if interactive:
        print("[type a command + Enter, e.g. help; Ctrl-C quits]", file=sys.stderr)
    end = time.time() + args.time if args.time is not None else None
    try:
        while end is None or time.time() < end:
            fds = [fd] + ([sys.stdin] if interactive else [])
            r, _, _ = select.select(fds, [], [], 0.1)
            if fd in r:
                try:
                    data = os.read(fd, 4096)
                except OSError:
                    data = b""
                if not data:  # device gone (rebooted / unplugged)
                    print("\n[port closed]", file=sys.stderr)
                    break
                sys.stdout.write(data.decode(errors="replace"))
                sys.stdout.flush()
            if interactive and sys.stdin in r:
                line = os.read(sys.stdin.fileno(), 256)
                if not line:
                    break
                os.write(fd, line.rstrip(b"\n") + b"\r\n")
    except KeyboardInterrupt:
        pass
    finally:
        os.close(fd)


if __name__ == "__main__":
    main()
