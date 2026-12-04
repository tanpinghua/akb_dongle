#ifndef USB_HID_H
#define USB_HID_H

#include <stdbool.h>
#include <stdint.h>

#define USB_HID_ITF_KEYBOARD 0
#define USB_HID_ITF_CONSUMER 1

// Initialise TinyUSB and route printf() to the CDC console.
void usb_hid_init(void);

// Call often from the main loop.
void usb_hid_task(void);

// Queue a keyboard state change (8-byte boot report). Duplicate states are dropped.
void usb_hid_keyboard(uint8_t modifiers, const uint8_t keys[6]);

// Queue a consumer-control state change (0 = released).
void usb_hid_consumer(uint16_t usage);

// LED state (NumLock=bit0, CapsLock=bit1, ScrollLock=bit2, ...) last set by the PC.
uint8_t usb_hid_leds(void);

// A program has the console port open (DTR set): the settings page, dongle_config.py, ...
bool usb_console_open(void);

// A computer has set up the USB port.
bool usb_hid_mounted(void);

// Callbacks implemented elsewhere
void usb_hid_leds_changed_cb(uint8_t leds);
void usb_console_command_cb(char c);

#endif
