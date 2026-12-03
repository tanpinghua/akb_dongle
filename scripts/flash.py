#!/usr/bin/env python3
"""Flash a UF2 to the Pico 2 W without pressing BOOTSEL.

1. If the board is already in BOOTSEL mode (RP2350 drive present), use it.
2. Otherwise reboot it into BOOTSEL mode:
     - dongle firmware:  open its USB console at 1200 baud
     - MicroPython:      run machine.bootloader() on the REPL
3. Mount the RP2350 drive with udisksctl (no root needed) and copy the UF2.
"""
import glob
import os
import shutil
import subprocess
import sys
import termios
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_UF2 = os.path.join(ROOT, "build", "akb_dongle.uf2")

DONGLE_IDS = {("1209", "0001")}
MICROPYTHON_IDS = {("2e8a", "0005")}
BOOT_LABELS = {"RP2350", "RPI-RP2"}


def usb_ids_for_tty(tty):
    """Return (vid, pid) of the USB device behind /dev/ttyACMx."""
    path = os.path.realpath(f"/sys/class/tty/{tty}/device")
    while path and path != "/":
        vid = os.path.join(path, "idVendor")
        if os.path.exists(vid):
            with open(vid) as f, open(os.path.join(path, "idProduct")) as g:
                return f.read().strip(), g.read().strip()
        path = os.path.dirname(path)
    return None


def find_tty(ids):
    for dev in sorted(glob.glob("/dev/ttyACM*")):
        if usb_ids_for_tty(os.path.basename(dev)) in ids:
            return dev
    return None


def find_boot_partition():
    out = subprocess.run(["lsblk", "-rno", "NAME,LABEL,MOUNTPOINT"],
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.split(" ")
        name = parts[0]
        label = parts[1].replace("\\x20", " ") if len(parts) > 1 else ""
        mount = parts[2].replace("\\x20", " ") if len(parts) > 2 else ""
        if label in BOOT_LABELS:
            return "/dev/" + name, mount
    return None, None


def touch_1200(dev):
    fd = os.open(dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        attrs[4] = attrs[5] = termios.B1200
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
    finally:
        try:
            os.close(fd)
        except OSError:
            pass


def micropython_bootloader(dev):
    fd = os.open(dev, os.O_RDWR | os.O_NOCTTY)
    try:
        os.write(fd, b"\r\x03\x03")
        time.sleep(0.3)
        os.write(fd, b"import machine; machine.bootloader()\r")
        time.sleep(0.3)
    finally:
        try:
            os.close(fd)
        except OSError:
            pass


def main():
    uf2 = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_UF2
    if not os.path.exists(uf2):
        sys.exit(f"{uf2} not found - run ./build.sh first")

    part, mount = find_boot_partition()
    if not part:
        dev = find_tty(DONGLE_IDS)
        if dev:
            print(f"Rebooting dongle on {dev} into BOOTSEL (1200 baud touch)")
            touch_1200(dev)
        else:
            dev = find_tty(MICROPYTHON_IDS)
            if dev:
                print(f"Rebooting MicroPython board on {dev} into BOOTSEL")
                micropython_bootloader(dev)
            else:
                sys.exit("No board found. Hold BOOTSEL while plugging the Pico in, then retry.")
        for _ in range(100):
            time.sleep(0.1)
            part, mount = find_boot_partition()
            if part:
                break
        if not part:
            sys.exit("Board did not appear in BOOTSEL mode")

    if not mount:
        for _ in range(30):
            # The desktop may auto-mount it; otherwise mount it ourselves
            part, mount = find_boot_partition()
            if mount:
                break
            r = subprocess.run(["udisksctl", "mount", "--no-user-interaction", "-b", part],
                               capture_output=True, text=True)
            if r.returncode == 0:
                part, mount = find_boot_partition()
                break
            time.sleep(0.3)
    if not mount:
        sys.exit(f"Could not mount {part}")

    print(f"Copying {os.path.basename(uf2)} to {mount}")
    shutil.copyfile(uf2, os.path.join(mount, os.path.basename(uf2)))
    os.sync()
    print("Done - the board reboots into the new firmware.")


if __name__ == "__main__":
    main()
