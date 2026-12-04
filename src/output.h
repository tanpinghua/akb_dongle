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

// Switch target (1..4): releases all keys on the old one, shows the new one's Caps Lock
// state on the keyboard and (Bluetooth) connects if needed. Returns false (and changes
// nothing) for a Bluetooth device number with no device paired.
bool out_select(int target);
int out_target(void);

// Milliseconds since the last switch (for the LED), UINT32_MAX if never switched.
uint32_t out_ms_since_switch(void);

// Caps Lock etc. of the active target (USB bitmap: NumLock=bit0, CapsLock=bit1, ...).
uint8_t out_leds(void);

// Called by bt_out.c when Bluetooth device dev sets its keyboard LEDs.
void out_bt_leds_changed(int dev, uint8_t leds);

// Call from the main loop. A few seconds after start-up, if no computer has set up the
// USB port (the dongle runs from a charger) and a Bluetooth device is paired, typing
// goes to the first paired Bluetooth device.
void out_task(void);

#endif
