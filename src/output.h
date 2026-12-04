#ifndef OUTPUT_H
#define OUTPUT_H

#include <stdbool.h>
#include <stdint.h>

// Where the translated keys go, numbered like the Fn shortcuts: 1 = the computer on USB,
// 2..4 = the Bluetooth devices 2..4 (the dongle acting as their Bluetooth keyboard, see
// bt_out.h). Fn+1..Fn+4 switch.

#define OUT_USB   1
#define OUT_LAST  4

// Key state from keymap.c, sent to the active target.
void out_keyboard(uint8_t modifiers, const uint8_t keys[6]);
void out_consumer(uint16_t usage);

// Switch target (1..4), as Fn+1..Fn+4 do: releases all keys on the old one, shows the new
// one's Caps Lock state on the keyboard and (Bluetooth) connects if needed. A Bluetooth
// device number with no device paired yet goes into pairing mode for that number (keys go
// nowhere until a device pairs). Any switch stops a pairing in progress; selecting the
// number being paired only stops it (it keeps the device it had). False for a bad number.
bool out_select(int target);

// Bluetooth device dev was unpaired: if typing went to it, it goes to the USB computer.
void out_device_gone(int dev);
int out_target(void);

// Typing goes to a paired Bluetooth device that isn't connected (yet): the dongle is trying
// to reach it (for the LED).
bool out_waiting(void);

// Pairing mode for Bluetooth device number target (2..4): the next device that pairs
// becomes that number (replacing the one there). Ignored for the USB computer.
void out_pair(int target);

// Milliseconds since the last switch (for the LED), UINT32_MAX if never switched.
uint32_t out_ms_since_switch(void);

// Caps Lock etc. of the active target (USB bitmap: NumLock=bit0, CapsLock=bit1, ...).
uint8_t out_leds(void);

// Called by bt_out.c when Bluetooth device dev sets its keyboard LEDs.
void out_bt_leds_changed(int dev, uint8_t leds);

// Call from the main loop. A few seconds after start-up, if no computer has set up the
// USB port (the dongle runs from a charger) and a Bluetooth device is paired, typing
// goes to the first paired Bluetooth device. While typing goes to a paired Bluetooth device
// that isn't connected, it keeps connecting (every 10 s after a failure); the other
// Bluetooth devices are disconnected 3 s after their last key and the last switch.
void out_task(void);

#endif
