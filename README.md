# AKB Dongle: Apple Bluetooth keyboard → USB (Pico 2 W)

**[Settings page](https://tanpinghua.github.io/akb_dongle/)** ·
**[Download firmware](https://github.com/tanpinghua/akb_dongle/releases/latest)** ·
[Install](#install-the-firmware) · [Pair the keyboard](#first-time-setup-pair-the-keyboard)

Turns a Bluetooth Classic keyboard (built for the Apple Wireless Keyboard A1314)
into a USB keyboard. The Pico 2 W pairs with the keyboard over Bluetooth and shows up
on the PC as a normal USB keyboard + media keys + a debug serial console.

```
keyboard ──Bluetooth Classic──▶ Pico 2 W ──USB──▶ PC
```

## What you need

- A **Raspberry Pi Pico 2 W** (the wireless one; a Pico 2 or the older Pico W won't work)
- An **Apple Wireless Keyboard A1314**: the aluminium one that takes 2 × AA batteries.
  Newer Magic Keyboards with a built-in battery are not supported.
- A USB cable that carries data (not a charge-only cable)

## Install the firmware

No tools needed; this works the same on Windows, macOS and Linux.

1. Download `akb_dongle-vX.Y.uf2` from the latest
   [release](https://github.com/tanpinghua/akb_dongle/releases/latest).
2. Unplug the Pico. **Press and hold the BOOTSEL button** on the Pico, plug in the USB
   cable, then release the button.
3. A drive called **RP2350** appears. Copy the `.uf2` file onto it.
4. The drive disappears and the Pico restarts as the AKB Dongle. As no keyboard is paired
   yet, it shows its own drive **AKB DONGLE** with the settings page; continue below.

**Updating** to a newer release works the same way. The keyboard pairing and your key
settings are kept.

## Settings page

Open **https://tanpinghua.github.io/akb_dongle/** in **Chrome** or **Edge**, click
**Connect to dongle** and choose **AKB Dongle**. The page runs in your browser and talks to the
dongle over USB; the dongle stays a normal keyboard. The same page is also on the dongle's own
USB drive (below), for use without internet.

## First-time setup: pair the keyboard

Use the [settings page](https://tanpinghua.github.io/akb_dongle/) online, or the copy stored on the
dongle itself:

1. A dongle without a paired keyboard shows its drive **AKB DONGLE** when it starts, and is
   already looking for a keyboard (LED blinks fast).
2. Open **AKB Dongle Settings.html** from that drive, or the
   [online page](https://tanpinghua.github.io/akb_dongle/), in **Google Chrome** or
   **Microsoft Edge** (other browsers can't talk to USB devices).
3. In section **1 Dongle**, click **Connect to dongle** and choose **AKB Dongle** in the list.
4. Section **2 Wireless Keyboard** says "Pairing – searching for a keyboard in pairing mode".
   (If not, click **Pair keyboard**.)
5. Turn the Apple keyboard off, then hold its power button until its light blinks.
6. When the page says **"Type 0000 then Enter on the keyboard now"**, type `0000` and press
   Enter on the Apple keyboard.
7. Section 2 now shows **Connected**, with the keyboard's name and battery level. You can change
   what the special keys do in section **3 Remap keys**.
8. Eject the AKB DONGLE drive when you're done.

From then on the keyboard reconnects by itself: just press a key to wake it.
On Linux, Chrome can only open the dongle if your user is in the `dialout` group
(`sudo usermod -aG dialout $USER`, then log out and in again).

## Layout

| Path | What |
|---|---|
| `src/` | firmware (C, Pico SDK + BTstack + TinyUSB) |
| `scripts/dongle_config.py` | settings tool (Windows + Linux) |
| `drive/` | `config.html` (web settings page) and `README.TXT` for the dongle's USB drive |
| `scripts/make_disk_image.py` | packs the drive files into a FAT12 image at build time |
| `scripts/flash.py` | flash without pressing BOOTSEL (Linux) |
| `scripts/console.py` | debug console (Linux) |
| `tests/` | host unit tests for the key mapping (`tests/run.sh`) |
| `setup.sh` | downloads the toolchain and Pico SDK into `tools/` |
| `tools/` | Arm GCC 14.3, Pico SDK 2.3.1, picotool (not in git) |

## Build from source (Linux)

Needs `git curl cmake ninja python3` and a host C/C++ compiler. Nothing is installed
system-wide: everything goes into `tools/`.

```sh
./setup.sh                    # once: downloads toolchain + Pico SDK into tools/
./build.sh                    # -> build/akb_dongle.uf2
python3 scripts/flash.py      # reboots the Pico into BOOTSEL and copies the UF2
python3 scripts/console.py    # live log + commands
```

First flash of a new Pico: hold BOOTSEL while plugging it in, then run `flash.py`
(or copy `build/akb_dongle.uf2` to the RP2350 drive).

## Pairing

1. Make sure the keyboard is not connected to another computer (remove it there).
2. Dongle LED blinking fast = searching. The dongle searches by itself whenever no keyboard is
   paired. To replace a paired keyboard, hold the Pico's BOOTSEL button 8 s (unpairs it, then
   searches), or use "Pair new keyboard" in the settings page.
3. Turn the keyboard off, then hold its power button until its LED blinks.
4. When the dongle connects, type **0000** then **Enter** on the keyboard.
5. LED solid = connected. The pairing is stored in flash; afterwards just press a key on
   the keyboard to wake it and it reconnects.

**Unpair** (settings page, `dongle_config.py unpair`, or hold BOOTSEL 8 s): the dongle forgets
the keyboard, disconnects it and starts looking for a keyboard to pair. To pair the keyboard
with another computer, unplug the dongle first, or it may connect to the keyboard again.

## LED

| LED | Meaning |
|---|---|
| fast blink | pairing (searching) |
| slow blink | connecting |
| on, short off-blink every second | keyboard wants the PIN: type **0000** + Enter on it now |
| short blip every 3 s | waiting for the paired keyboard |
| on, blinks off briefly on each key press | connected |
| two quick flashes every 2 s | the USB drive is shown |
| three quick flashes every 2 s | a settings tool (web page, `dongle_config.py`) is connected |

## Button (BOOTSEL)

The action happens when you release the button; the LED shows what you will get.

| Hold | LED while holding | On release |
|---|---|---|
| under 8 s | off | nothing |
| 8 s or more | fast blink | unpair the keyboard; the dongle then looks for a new one |

## USB drive with the settings tools

When the dongle starts without a paired keyboard (e.g. freshly flashed), it shows a read-only
drive **AKB DONGLE** with the settings tools, so it's ready for pairing without internet. Once a
keyboard is paired, use the [online settings page](https://tanpinghua.github.io/akb_dongle/)
(or the console command `drive on`).

- `AKB Dongle Settings.html` — open in **Chrome or Edge**, click "Connect to dongle", pick "AKB Dongle".
  Shows the keyboard's battery, name and connection, and a picture of the keyboard: click a
  special key (fn, control, option, command, Eject, F-row) to choose what it sends.
  Nothing to install; uses Web Serial.
- `dongle_config.py` — the same settings from the command line (Python 3).
- `README.TXT` — short instructions.

Eject the drive to hide it. The files are built into the
firmware from `drive/` and `scripts/dongle_config.py`, so they always match the firmware.

## Settings tool (Windows + Linux)

`scripts/dongle_config.py` is a single-file Python 3 script (standard library only), so it can
be copied to any PC the dongle is plugged into. Settings are stored in the dongle's flash and
work without the script running.

```sh
python3 scripts/dongle_config.py              # interactive menu
python3 scripts/dongle_config.py show         # settings + keyboard status (battery, name, ...)
python3 scripts/dongle_config.py set right_cmd ctrl
python3 scripts/dongle_config.py set right_option win
python3 scripts/dongle_config.py set top_row fkeys     # or media
python3 scripts/dongle_config.py set eject delete      # or eject
python3 scripts/dongle_config.py pc-layout             # fn=ctrl control=fn option=win command=alt
python3 scripts/dongle_config.py mac-layout            # special keys back to the Apple defaults
python3 scripts/dongle_config.py reset
```

On Windows use `py dongle_config.py ...`; the port is found automatically (or pass
`--port COM5`). On Linux your user needs to be in the `dialout` group.

| Setting | Values | Effect |
|---|---|---|
| `fn` | ctrl / alt / win / **fn** | what the fn key sends |
| `left_ctrl` | **ctrl** / alt / win / fn | what the control key sends |
| `left_option` | ctrl / **alt** / win / fn | what the left option key sends |
| `left_cmd` | ctrl / alt / **win** / fn | what the left command key sends |
| `right_cmd` | ctrl / alt / **win** / fn | what the right command key sends |
| `right_option` | ctrl / **alt** / win / fn | what the right option key sends |
| `top_row` | **media** / fkeys | media: F1/F2 brightness, F7–F9 prev/play/next, F10–F12 mute/vol, Fn+F-key = plain F-key. fkeys: the reverse |
| `eject` | **eject** / delete | what the Eject key sends |

Left keys send the left-hand Ctrl/Alt/Win, right keys the right-hand ones (right Alt is AltGr
on many keyboard layouts). Several keys may send the same thing. Settings saved by early
development builds (`swap_fn_ctrl`, `swap_alt_cmd`) are converted automatically.

## Keys

- "Fn" below means whichever key is set to send `fn` (the fn key by default).
- Fn+Esc toggles `top_row` from the keyboard.
- Fn+←/→/↑/↓ = Home/End/PgUp/PgDn, Fn+Backspace = Delete, Fn+Enter = Insert.
- Caps Lock LED follows the PC.
- The battery level is read from the keyboard when it connects and every 5 minutes.

## Tests

`tests/run.sh` builds and runs host-side unit tests of the key mapping and settings storage
(needs a native C compiler; uses the SDK headers from `tools/`).

## Console (debugging)

`python3 scripts/console.py` (Linux) shows the live log; type a command + Enter:
`status`, `get`, `set NAME VALUE`, `reset`, `pair`, `unpair`, `drive [on|off]`,
`raw` (hexdump every report), `boot` (reboot to bootloader), `help`.

## License

This project's code is under the [MIT license](LICENSE). The firmware is built with the
[Pico SDK](https://github.com/raspberrypi/pico-sdk) (BSD-3-Clause), which brings
[TinyUSB](https://github.com/hathach/tinyusb) (MIT) and [BTstack](https://github.com/bluekitchen/btstack).
BTstack has its own license; Raspberry Pi's agreement with BlueKitchen covers its use on
Raspberry Pi's own chips such as the RP2350 on the Pico 2 W. See the SDK and BTstack for details.

The USB IDs `1209:0001` are the [pid.codes](https://pid.codes) test IDs, meant for private
use and testing; get your own PID before distributing devices.
