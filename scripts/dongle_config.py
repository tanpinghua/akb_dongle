#!/usr/bin/env python3
"""Configure the AKB Dongle (Windows + Linux, Python 3.7+, no extra packages).

Usage:
  python dongle_config.py                     interactive menu
  python dongle_config.py show                show settings and keyboard status
  python dongle_config.py set NAME VALUE      change one setting
  python dongle_config.py pc-layout           PC order: fn=ctrl, control=fn, option=win, command=alt
  python dongle_config.py mac-layout          special keys back to the Apple defaults
  python dongle_config.py reset               all settings back to default
  python dongle_config.py pair                pair a new keyboard
  python dongle_config.py unpair              forget the keyboard, then look for a new one
  python dongle_config.py host-pair N         pair Bluetooth device N (2, 3 or 4): the dongle as its keyboard
  python dongle_config.py host-unpair N       forget Bluetooth device N
  python dongle_config.py target N            type on the USB computer (1) or Bluetooth device N (like Fn+N)
  add --port COM5 (Windows) or --port /dev/ttyACM0 (Linux) if auto-detect fails

Settings (NAME VALUE):
  fn            ctrl|alt|win|fn   what the fn key sends                 (default fn)
  left_ctrl     ctrl|alt|win|fn   what the control key sends            (default ctrl)
  left_option   ctrl|alt|win|fn   what the left option key sends        (default alt)
  left_cmd      ctrl|alt|win|fn   what the left command key sends       (default win)
  right_cmd     ctrl|alt|win|fn   what the right command key sends      (default win)
  right_option  ctrl|alt|win|fn   what the right option key sends       (default alt)
                Left keys send left Ctrl/Alt/Win, right keys the right-hand ones.
                "fn" = the dongle's Fn: Fn+arrows = Home/End/PgUp/PgDn, Fn+Backspace = Delete,
                Fn+Enter = Insert, Fn+Esc switches the top row.
  top_row       media|fkeys   media: F1..F12 are brightness/media/volume, Fn+F1 = F1
                              fkeys: F1..F12 are plain, Fn+F1 = brightness etc.
  eject         eject|delete  what the Eject key sends

Settings are stored in the dongle and apply immediately; nothing runs on the PC afterwards.
"""
import argparse
import os
import re
import sys
import time

VID, PID = "1209", "0001"   # dongle USB IDs (see src/usb_descriptors.c)

MOD = {"ctrl": "Ctrl", "alt": "Alt", "win": "Win", "fn": "Fn"}
SETTINGS = [
    # name,          label,                         values -> description,  default
    ("fn",           "fn key sends",                MOD, "fn"),
    ("left_ctrl",    "control key sends",           MOD, "ctrl"),
    ("left_option",  "Left option key sends",       MOD, "alt"),
    ("left_cmd",     "Left command key sends",      MOD, "win"),
    ("right_cmd",    "Right command key sends",     MOD, "win"),
    ("right_option", "Right option key sends",      MOD, "alt"),
    ("top_row",      "Top row F1-F12",              {"media": "media keys (Fn+F1 = F1)",
                                                     "fkeys": "F1-F12 (Fn+F1 = media key)"}, "media"),
    ("eject",        "Eject key sends",             {"eject": "Eject", "delete": "Delete"}, "eject"),
]
PC_LAYOUT = {"fn": "ctrl", "left_ctrl": "fn", "left_option": "win", "left_cmd": "alt",
             "right_cmd": "alt", "right_option": "win"}
MAC_LAYOUT = {name: default for name, _, choices, default in SETTINGS if choices is MOD}


# --------------------------------------------------------------------------------------
# Serial port access (stdlib only)
# --------------------------------------------------------------------------------------

if os.name == "nt":
    import ctypes
    from ctypes import wintypes
    import winreg

    _k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _INVALID_HANDLE = ctypes.c_void_p(-1).value

    class _DCB(ctypes.Structure):
        _fields_ = [("DCBlength", wintypes.DWORD), ("BaudRate", wintypes.DWORD),
                    ("fBits", wintypes.DWORD), ("wReserved", wintypes.WORD),
                    ("XonLim", wintypes.WORD), ("XoffLim", wintypes.WORD),
                    ("ByteSize", ctypes.c_ubyte), ("Parity", ctypes.c_ubyte),
                    ("StopBits", ctypes.c_ubyte), ("XonChar", ctypes.c_char),
                    ("XoffChar", ctypes.c_char), ("ErrorChar", ctypes.c_char),
                    ("EofChar", ctypes.c_char), ("EvtChar", ctypes.c_char),
                    ("wReserved1", wintypes.WORD)]

    class _COMMTIMEOUTS(ctypes.Structure):
        _fields_ = [("ReadIntervalTimeout", wintypes.DWORD),
                    ("ReadTotalTimeoutMultiplier", wintypes.DWORD),
                    ("ReadTotalTimeoutConstant", wintypes.DWORD),
                    ("WriteTotalTimeoutMultiplier", wintypes.DWORD),
                    ("WriteTotalTimeoutConstant", wintypes.DWORD)]

    _k32.CreateFileW.restype = wintypes.HANDLE
    _k32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                                 wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    _k32.GetCommState.argtypes = [wintypes.HANDLE, ctypes.POINTER(_DCB)]
    _k32.SetCommState.argtypes = [wintypes.HANDLE, ctypes.POINTER(_DCB)]
    _k32.SetCommTimeouts.argtypes = [wintypes.HANDLE, ctypes.POINTER(_COMMTIMEOUTS)]
    _k32.ReadFile.argtypes = [wintypes.HANDLE, wintypes.LPVOID, wintypes.DWORD,
                              ctypes.POINTER(wintypes.DWORD), wintypes.LPVOID]
    _k32.WriteFile.argtypes = [wintypes.HANDLE, wintypes.LPCVOID, wintypes.DWORD,
                               ctypes.POINTER(wintypes.DWORD), wintypes.LPVOID]
    _k32.CloseHandle.argtypes = [wintypes.HANDLE]
    _k32.EscapeCommFunction.argtypes = [wintypes.HANDLE, wintypes.DWORD]

    def find_ports():
        """COM ports belonging to the dongle that are currently present."""
        present = set()
        try:
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DEVICEMAP\SERIALCOMM") as k:
                i = 0
                while True:
                    try:
                        present.add(str(winreg.EnumValue(k, i)[1]).upper())
                    except OSError:
                        break
                    i += 1
        except OSError:
            pass
        ports = []
        prefix = f"VID_{VID}&PID_{PID}".upper()
        try:
            usb = winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SYSTEM\CurrentControlSet\Enum\USB")
        except OSError:
            return ports
        with usb:
            i = 0
            while True:
                try:
                    dev = winreg.EnumKey(usb, i)
                except OSError:
                    break
                i += 1
                if not dev.upper().startswith(prefix):
                    continue
                with winreg.OpenKey(usb, dev) as dk:
                    j = 0
                    while True:
                        try:
                            inst = winreg.EnumKey(dk, j)
                        except OSError:
                            break
                        j += 1
                        try:
                            with winreg.OpenKey(dk, inst + r"\Device Parameters") as pk:
                                name = str(winreg.QueryValueEx(pk, "PortName")[0])
                        except OSError:
                            continue
                        if name.upper() in present and name not in ports:
                            ports.append(name)
        return ports

    class Serial:
        def __init__(self, name):
            path = name if name.startswith("\\\\.\\") else "\\\\.\\" + name
            h = _k32.CreateFileW(path, 0xC0000000, 0, None, 3, 0, None)  # R/W, OPEN_EXISTING
            if h is None or h == _INVALID_HANDLE:
                raise OSError(f"cannot open {name} (Windows error {ctypes.get_last_error()}); "
                              "is another program using it?")
            self.h = h
            dcb = _DCB()
            dcb.DCBlength = ctypes.sizeof(_DCB)
            _k32.GetCommState(h, ctypes.byref(dcb))
            dcb.BaudRate = 115200            # never 1200: that reboots the dongle into its bootloader
            dcb.ByteSize, dcb.Parity, dcb.StopBits = 8, 0, 0
            dcb.fBits = 0x0001 | (1 << 4) | (1 << 12)   # binary mode, DTR on, RTS on
            _k32.SetCommState(h, ctypes.byref(dcb))
            # Reads return immediately with whatever is available
            to = _COMMTIMEOUTS(0xFFFFFFFF, 0, 0, 0, 2000)
            _k32.SetCommTimeouts(h, ctypes.byref(to))

        def write(self, data):
            n = wintypes.DWORD()
            if not _k32.WriteFile(self.h, data, len(data), ctypes.byref(n), None):
                raise OSError(f"write failed (Windows error {ctypes.get_last_error()})")

        def read(self, timeout):
            end = time.time() + timeout
            buf = ctypes.create_string_buffer(4096)
            n = wintypes.DWORD()
            while True:
                if not _k32.ReadFile(self.h, buf, 4096, ctypes.byref(n), None):
                    raise OSError(f"read failed (Windows error {ctypes.get_last_error()})")
                if n.value:
                    return buf.raw[:n.value]
                if time.time() >= end:
                    return b""
                time.sleep(0.02)

        def close(self):
            _k32.EscapeCommFunction(self.h, 6)   # CLRDTR: the dongle sees the tool is gone
            _k32.CloseHandle(self.h)

else:
    import glob
    import select
    import termios

    def _usb_ids(tty):
        path = os.path.realpath(f"/sys/class/tty/{tty}/device")
        while path and path != "/":
            if os.path.exists(os.path.join(path, "idVendor")):
                with open(os.path.join(path, "idVendor")) as f, open(os.path.join(path, "idProduct")) as g:
                    return f.read().strip().lower(), g.read().strip().lower()
            path = os.path.dirname(path)
        return None

    def find_ports():
        return [dev for dev in sorted(glob.glob("/dev/ttyACM*"))
                if _usb_ids(os.path.basename(dev)) == (VID.lower(), PID.lower())]

    class Serial:
        def __init__(self, name):
            try:
                self.fd = os.open(name, os.O_RDWR | os.O_NOCTTY)
            except PermissionError:
                raise OSError(f"no permission for {name}: add yourself to the 'dialout' group "
                              "(sudo usermod -aG dialout $USER, then log in again)")
            a = termios.tcgetattr(self.fd)
            a[0] = 0
            a[1] = 0
            # HUPCL: drop DTR on close, so the dongle knows the tool is gone (its LED shows it)
            a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL | termios.HUPCL
            a[3] = 0
            a[4] = a[5] = termios.B115200    # never 1200: that reboots the dongle into its bootloader
            termios.tcsetattr(self.fd, termios.TCSANOW, a)

        def write(self, data):
            os.write(self.fd, data)

        def read(self, timeout):
            r, _, _ = select.select([self.fd], [], [], timeout)
            if not r:
                return b""
            data = os.read(self.fd, 4096)
            if not data:
                raise OSError("dongle disconnected")
            return data

        def close(self):
            os.close(self.fd)


# --------------------------------------------------------------------------------------
# Dongle protocol (see src/console.h)
# --------------------------------------------------------------------------------------

_STAMP = re.compile(r"^\[\s*\d+\.\d+\]\s?")


def _parse_kv(line):
    return dict(tok.split("=", 1) for tok in line.split()[1:] if "=" in tok)


class Dongle:
    def __init__(self, port=None):
        if port is None:
            ports = find_ports()
            if not ports:
                raise OSError("dongle not found - is it plugged in? (or pass --port)")
            port = ports[0]
        self.port = port
        self.ser = Serial(port)
        self._buf = b""
        # Throw away old log output buffered in the dongle, and terminate any
        # partial command line it may have received.
        while self.ser.read(0.2):
            pass
        self.ser.write(b"\r\n")
        while self.ser.read(0.2):
            pass

    def close(self):
        self.ser.close()

    def _lines(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            while b"\n" in self._buf:
                raw, self._buf = self._buf.split(b"\n", 1)
                yield _STAMP.sub("", raw.decode(errors="replace").strip("\r"))
            self._buf += self.ser.read(max(0.0, min(0.2, end - time.time())))

    def command(self, cmd, done=lambda line: line.startswith(("CFG ", "ERR"))):
        """Send a command and return the reply lines up to (and including) the final one."""
        self.ser.write(cmd.encode() + b"\r\n")
        lines = []
        for line in self._lines(3.0):
            lines.append(line)
            if done(line):
                if line.startswith("ERR"):
                    raise ValueError(line[4:])
                return lines
        raise TimeoutError(f"no answer to '{cmd}' - is this the dongle's port?")

    def get_config(self):
        return _parse_kv(self.command("get")[-1])

    def set(self, name, value):
        return _parse_kv(self.command(f"set {name} {value}")[-1])

    def reset(self):
        return _parse_kv(self.command("reset")[-1])

    def status(self):
        lines = self.command("status")
        sta = _parse_kv(next((l for l in lines if l.startswith("STA ")), "STA"))
        name = next((l[4:].strip() for l in lines if l.startswith("KBN ")), "")
        if name:
            sta["name"] = name
        devs = {}
        for line in lines:
            if line.startswith("BTD "):
                d = _parse_kv(line)
                devs[d.get("dev")] = d
        for line in lines:
            m = re.match(r"BTN (\d+) (.*)$", line)
            if m and m.group(1) in devs:
                devs[m.group(1)]["name"] = m.group(2).strip()
        if devs:
            sta["devices"] = devs
        cfg = _parse_kv(lines[-1])
        if "fn" not in cfg:
            raise ValueError("the dongle's firmware is older than this script; install the latest "
                             "firmware from https://github.com/tanpinghua/akb_dongle/releases/latest")
        return sta, cfg

    def pair(self):
        self.command("pair", done=lambda l: l.startswith(("OK", "ERR")))

    def unpair(self):
        self.command("unpair", done=lambda l: l.startswith(("OK", "ERR")))

    def _need_host_support(self):
        if "devices" not in self.status()[0]:
            raise ValueError("the dongle's firmware is too old for a Bluetooth device (needs 1.1); install the "
                             "latest firmware from https://github.com/tanpinghua/akb_dongle/releases/latest")

    def host(self, action, dev):
        self._need_host_support()
        self.command(f"host {action} {dev}", done=lambda l: l.startswith(("OK", "ERR")))

    def target(self, where):
        self._need_host_support()
        self.command(f"target {where}", done=lambda l: l.startswith(("OK", "ERR")))


# --------------------------------------------------------------------------------------
# UI
# --------------------------------------------------------------------------------------

def normalize(name, value):
    name = name.lower().replace("-", "_")
    known = {s[0]: s for s in SETTINGS}
    if name not in known:
        raise ValueError(f"unknown setting '{name}' (choose from: {', '.join(known)})")
    value = value.lower()
    choices = known[name][2]
    if value not in choices:
        raise ValueError(f"bad value '{value}' for {name} (choose from: {', '.join(choices)})")
    return name, value


def describe(name, value):
    for n, _, choices, default in SETTINGS:
        if n == name:
            return choices.get(value, value) + ("" if value == default else "   (changed)")
    return value


def print_settings(cfg):
    for i, (name, label, _, _) in enumerate(SETTINGS, 1):
        print(f"  {i}  {label:.<30} {describe(name, cfg.get(name, '?'))}")


def duration(sec):
    sec = int(sec)
    if sec < 60:
        return "under a minute"
    if sec < 3600:
        return f"{sec // 60} min"
    return f"{sec // 3600} h {sec % 3600 // 60} min"


def print_status(sta):
    state = sta.get("state", "?")
    kb = sta.get("keyboard", "none")
    name = sta.get("name")
    print(f"  Keyboard: {state}" + (f" - {name}" if name else "") + f" ({kb})")
    details = []
    bat = sta.get("battery", "-1")
    if bat not in ("-1", ""):
        details.append(f"battery {bat}%" + ("  - replace soon!" if int(bat) <= 10 else ""))
    if sta.get("connected", "-1") not in ("-1", ""):
        details.append("connected for " + duration(sta["connected"]))
        details.append("Caps Lock " + ("on" if sta.get("caps") == "1" else "off"))
    if sta.get("fw"):
        details.append("firmware " + sta["fw"])
    if details:
        print("  " + ", ".join(details))
    devs = sta.get("devices")
    if devs:   # firmware 1.1+
        for n in DEVICES:
            d = devs.get(n, {})
            host, state = d.get("host", "none"), d.get("state", "none")
            if host == "none":
                line = "pairing - " + HOST_STATE["pairing"].format(n=n) if state == "pairing" else "none"
            else:
                line = f"{d.get('name') or 'paired'} ({host}), " + HOST_STATE.get(state, state).format(n=n)
                if state == "connected" and d.get("connected", "-1") != "-1":
                    line += " for " + duration(d["connected"])
            print(f"  Bluetooth device {n}: {line}")
        t = sta.get("target", "1")
        print("  Typing goes to: " + ("1, the USB computer" if t == "1" else
                                      f"{t}, Bluetooth device {t}" + (f" ({devs[t]['name']})" if devs.get(t, {}).get("name") else "")))


DEVICES = ("2", "3", "4")

HOST_STATE = {
    "pairing": "on the device, add a Bluetooth keyboard and choose \"AKB Dongle (BT{n})\"",
    "idle": "paired, not connected",
    "connecting": "connecting",
    "connected": "connected",
}
HOST_PAIR_HELP = ("Pairing: on the device, open its Bluetooth settings, add a new device (keyboard) and choose\n"
                  "\"AKB Dongle (BT{n})\". The dongle waits 2 minutes. Then press Fn+{n} on the keyboard to type on it.\n"
                  "(On the keyboard: hold Fn+{n} for 3 seconds to start pairing.)")


def ask_device(question):
    answer = input(f"  {question} (2, 3 or 4; Enter = cancel): ").strip()
    return answer if answer in DEVICES else None


def choose(name, cfg):
    """Ask for a new value of one setting; two-value settings simply toggle."""
    label, choices = next((l, c) for n, l, c, _ in SETTINGS if n == name)
    keys = list(choices)
    current = cfg.get(name)
    if len(keys) == 2:
        return keys[(keys.index(current) + 1) % 2] if current in keys else keys[0]
    print(f"  {label}: " + "   ".join(f"{i}) {choices[k]}" + (" *" if k == current else "")
                                       for i, k in enumerate(keys, 1)))
    answer = input("  New value (Enter = keep): ").strip().lower()
    if answer.isdigit() and 1 <= int(answer) <= len(keys):
        return keys[int(answer) - 1]
    return answer if answer in keys else None


def menu(d):
    while True:
        sta, cfg = d.status()
        print()
        print(f"AKB Dongle  [{d.port}]")
        print_status(sta)
        print()
        print_settings(cfg)
        print()
        print("  r  Reset all settings to default")
        print("  p  Pair a new keyboard")
        print("  u  Unpair the keyboard (the dongle then looks for a new one)")
        if "devices" in sta:
            print("  b  Pair a Bluetooth device (the dongle as its keyboard)")
            print("  x  Unpair a Bluetooth device")
            print("  t  Choose where to type (1 = USB computer, 2-4 = Bluetooth device; or Fn+1..Fn+4)")
        print("  q  Quit")
        try:
            choice = input("Choose: ").strip().lower()
            if choice in ("q", "quit", "exit", ""):
                return
            if choice.isdigit() and 1 <= int(choice) <= len(SETTINGS):
                name = SETTINGS[int(choice) - 1][0]
                value = choose(name, cfg)
                if value and value != cfg.get(name):
                    d.set(name, value)
            elif choice == "r":
                d.reset()
            elif choice == "u":
                if input("  Unpair the keyboard? [y/N] ").strip().lower() == "y":
                    d.unpair()
                    print("Unpaired. The dongle is looking for a keyboard: hold the keyboard's power button")
                    print("until its light blinks, then type 0000 and Enter on it when asked.")
            elif choice == "p":
                d.pair()
                print("Pairing: hold the keyboard's power button until its light blinks; when the dongle's")
                print("LED is on with a short blink each second, type 0000 then Enter on the keyboard.")
            elif choice == "b" and "devices" in sta:
                n = ask_device("Pair as Bluetooth device")
                if n:
                    d.host("pair", n)
                    print(HOST_PAIR_HELP.format(n=n))
            elif choice == "x" and "devices" in sta:
                n = ask_device("Unpair Bluetooth device")
                if n and input(f"  Unpair Bluetooth device {n}? [y/N] ").strip().lower() == "y":
                    d.host("unpair", n)
                    print(f"Unpaired. Remove \"AKB Dongle (BT{n})\" from the device's Bluetooth list too.")
            elif choice == "t" and "devices" in sta:
                n = input("  Type on (1 = USB computer, 2-4 = Bluetooth device): ").strip()
                if n in ("1",) + DEVICES:
                    d.target(n)
            else:
                print("?")
        except (EOFError, KeyboardInterrupt):
            print()
            return


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(errors="replace")   # keyboard names may contain characters the console can't show
    ap = argparse.ArgumentParser(description="Configure the AKB Dongle.",
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split("Settings (NAME VALUE):", 1)[1])
    ap.add_argument("--port", help="serial port, e.g. COM5 or /dev/ttyACM0 (default: auto-detect)")
    ap.add_argument("command", nargs="?", default="menu",
                    choices=["menu", "show", "set", "pc-layout", "mac-layout", "reset", "pair", "unpair",
                             "host-pair", "host-unpair", "target"])
    ap.add_argument("args", nargs="*")
    a = ap.parse_args()

    try:
        d = Dongle(a.port)
    except OSError as e:
        sys.exit(f"Error: {e}")

    try:
        if a.command == "menu":
            menu(d)
            return
        if a.command == "set":
            if len(a.args) != 2:
                sys.exit("usage: dongle_config.py set NAME VALUE   (see --help)")
            d.set(*normalize(*a.args))
        elif a.command in ("pc-layout", "mac-layout"):
            for name, value in (PC_LAYOUT if a.command == "pc-layout" else MAC_LAYOUT).items():
                d.set(name, value)
        elif a.command == "reset":
            d.reset()
        elif a.command == "pair":
            d.pair()
            print("Pairing mode started.")
        elif a.command == "unpair":
            d.unpair()
            print("Keyboard unpaired; the dongle is looking for a keyboard to pair.")
        elif a.command in ("host-pair", "host-unpair"):
            if len(a.args) != 1 or a.args[0] not in DEVICES:
                sys.exit(f"usage: dongle_config.py {a.command} N   (N = 2, 3 or 4)")
            if a.command == "host-pair":
                d.host("pair", a.args[0])
                print(HOST_PAIR_HELP.format(n=a.args[0]))
            else:
                d.host("unpair", a.args[0])
                print(f"Bluetooth device {a.args[0]} unpaired. Remove \"AKB Dongle (BT{a.args[0]})\" "
                      "from its Bluetooth list too.")
        elif a.command == "target":
            where = a.args[0].lower() if len(a.args) == 1 else ""
            where = {"usb": "1"}.get(where, where)
            if where not in ("1",) + DEVICES:
                sys.exit("usage: dongle_config.py target N   (1 = USB computer, 2-4 = Bluetooth device)")
            d.target(where)
        sta, cfg = d.status()
        print_status(sta)
        print_settings(cfg)
    except (ValueError, TimeoutError, OSError) as e:
        sys.exit(f"Error: {e}")
    finally:
        d.close()


if __name__ == "__main__":
    main()
