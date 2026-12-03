# Changelog

## v1.0

First release of the AKB Dongle firmware for the **Raspberry Pi Pico 2 W**. It connects to an
**Apple Wireless Keyboard A1314** (aluminium, 2 × AA batteries) over Bluetooth and shows up on
the computer as a normal USB keyboard with media keys.

**Install:** download `akb_dongle-v1.0.uf2` below. Hold the Pico's BOOTSEL button while you plug
it in, then copy the file onto the **RP2350** drive that appears.

**Pair the keyboard:** the Pico restarts, shows a drive called **AKB DONGLE** and starts looking
for a keyboard. Open **AKB Dongle Settings.html** from it (or the
[online page](https://tanpinghua.github.io/akb_dongle/)) in Chrome or Edge, click
**Connect to dongle**, put the keyboard in pairing mode and follow the page.
Full instructions: [README](https://github.com/tanpinghua/akb_dongle#install-the-firmware).

What it does:
- Bluetooth pairing with the keyboard, automatic reconnect, Caps Lock light
- Keyboard battery level and name
- Remap fn, control, option and command (left and right separately) to Ctrl, Alt, Win or Fn
- Top row as media keys or F1–F12 (Fn+Esc switches), Eject key as Eject or Delete
- Fn shortcuts: Home/End/Page Up/Page Down, Delete, Insert
- Settings page that runs in Chrome or Edge (no install), online at
  https://tanpinghua.github.io/akb_dongle/ and also on a USB drive the dongle shows at start-up
  while no keyboard is paired; plus `dongle_config.py` for Windows and Linux
- Hold the BOOTSEL button 8 s to unpair the keyboard (the dongle then looks for a new one)
- Status LED patterns (see the settings page or the README)
