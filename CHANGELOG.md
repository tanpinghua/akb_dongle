# Changelog

## v1.1

**New: up to three more devices over Bluetooth.** The dongle can now also be a Bluetooth
keyboard (with media keys) for up to three more devices, such as tablets, phones or other
computers, while it stays the USB keyboard of the computer it is plugged into.
- **Fn+1** types on the USB computer, **Fn+2**, **Fn+3** and **Fn+4** on Bluetooth device 2, 3
  and 4; the dongle LED blinks 1–4 times. The dongle connects to the device you switch to
  (what you type meanwhile arrives once it is connected) and disconnects from the others, so
  their own on-screen keyboards work.
- If the device you type on is off or out of range, the LED blinks slowly and the dongle keeps
  trying, so it connects as soon as the device is back.
- Key remapping and the Caps Lock light follow the device you type on.
- Pair them in the [settings page](https://tanpinghua.github.io/akb_dongle/), section
  **4 Bluetooth devices** (or `dongle_config.py host-pair 2`): on the device, add a Bluetooth
  keyboard and choose **AKB Dongle (BT2)** (BT3, BT4: the name shows the number, so each device
  lists the dongle with its own number). Or on the keyboard: hold **Fn + the number for 3 s**
  (also to pair a device again), or press Fn + a free number. While pairing, Fn + any number
  stops it (the same number again keeps the device it had). To move a device to another number,
  start pairing for that number and connect to the dongle from the device. When a device forgets
  the dongle, the dongle forgets it too and starts pairing for its number.
- Powered from a charger instead of a computer, the dongle types on the first Bluetooth device.
- Unpairing the keyboard keeps the Bluetooth devices, and the other way round.

Settings page: new section **4 Bluetooth devices** (where typing goes, pair / replace / unpair
each device); the Wireless Keyboard is now section 5; keys 1–4 in the keyboard drawing show
USB / BT2 / BT3 / BT4. `dongle_config.py`: `host-pair N`, `host-unpair N`, `target N`, and the
menu entries b / x / t.

**Install:** download `akb_dongle-v1.1.uf2` below. Hold the Pico's BOOTSEL button while you plug
it in, then copy the file onto the **RP2350** drive that appears. The keyboard pairing and your
key settings are kept.

## v1.0

First release of the AKB Dongle firmware for the **Raspberry Pi Pico 2 W**. It connects to an
**Apple Wireless Keyboard A1314** (aluminium, 2 × AA batteries) over Bluetooth and shows up on
the computer as a normal USB keyboard with media keys.

**Install:** download `akb_dongle-v1.0.uf2` below. Hold the Pico's BOOTSEL button while you plug
it in, then copy the file onto the **RP2350** drive that appears.

**Pair the keyboard:** the Pico restarts and starts looking for a keyboard. Open the
[settings page](https://tanpinghua.github.io/akb_dongle/) in Chrome or Edge, click
**Connect to dongle**, put the keyboard in pairing mode and follow the page.
Full instructions: [README](https://github.com/tanpinghua/akb_dongle#install-the-firmware).

What it does:
- Bluetooth pairing with the keyboard, automatic reconnect, Caps Lock light
- Keyboard battery level and name
- Remap fn, control, option and command (left and right separately) to Ctrl, Alt, Win or Fn
- Settings are saved in the dongle's flash memory: they work on any computer, with no software
  running, and stay through firmware updates and re-pairing
- Top row as media keys or F1–F12 (Fn+Esc switches), Eject key as Eject or Delete
- Fn shortcuts: Home/End/Page Up/Page Down, Delete, Insert
- Settings page that runs in Chrome or Edge (no install):
  https://tanpinghua.github.io/akb_dongle/; plus `dongle_config.py` for Windows and Linux
- Hold the BOOTSEL button 8 s to unpair the keyboard (the dongle then looks for a new one)
- Status LED patterns (see the settings page or the README)
