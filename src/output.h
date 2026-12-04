#ifndef OUTPUT_H
#define OUTPUT_H

#include <stdbool.h>
#include <stdint.h>

// Where the translated keys go: the computer on USB, or the device paired over Bluetooth
// (the dongle acting as a Bluetooth keyboard, see bt_out.h). Fn+1 / Fn+2 switch.

typedef enum {
    OUT_USB = 0,
    OUT_BT  = 1,
} out_target_t;

// Key state from keymap.c, sent to the active target.
void out_keyboard(uint8_t modifiers, const uint8_t keys[6]);
void out_consumer(uint16_t usage);

// Switch target: releases all keys on the old one, shows the new one's Caps Lock state
// on the keyboard and (Bluetooth) connects if needed. Ignored for OUT_BT while no
// Bluetooth device is paired.
void out_select(out_target_t target);
out_target_t out_target(void);
const char *out_target_name(out_target_t target);

// Milliseconds since the last switch (for the LED), UINT32_MAX if never switched.
uint32_t out_ms_since_switch(void);

// Caps Lock etc. of the active target (USB bitmap: NumLock=bit0, CapsLock=bit1, ...).
uint8_t out_leds(void);

// Called by bt_out.c when the Bluetooth device sets its keyboard LEDs.
void out_bt_leds_changed(uint8_t leds);

// Call from the main loop. A few seconds after start-up, if no computer has set up the
// USB port (the dongle runs from a charger) and a Bluetooth device is paired, typing
// goes to the Bluetooth device.
void out_task(void);

#endif
