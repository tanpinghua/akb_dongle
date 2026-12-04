#ifndef BT_KEYBOARD_H
#define BT_KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BT_KB_OFF,          // Bluetooth not running yet
    BT_KB_IDLE,         // waiting for the paired keyboard to (re)connect
    BT_KB_PAIRING,      // searching for a keyboard in pairing mode
    BT_KB_CONNECTING,
    BT_KB_WAIT_PIN,     // keyboard asked for the PIN: type it on the keyboard now
    BT_KB_CONNECTED,
} bt_kb_status_t;

#include "btstack.h"

// Set up BTstack (call after cyw43_arch_init), then bt_out_init(), then power on.
void bt_keyboard_init(void);
void bt_keyboard_power_on(void);

// addr is the paired keyboard.
bool bt_keyboard_is_keyboard(const bd_addr_t addr);

bt_kb_status_t bt_keyboard_status(void);

// Look for a new keyboard (the old pairing is kept until a new one succeeds).
void bt_keyboard_start_pairing(void);

// Forget the paired keyboard (not the Bluetooth device of bt_out.h), disconnect, and look
// for a new keyboard (pairing mode without time limit, as with no keyboard paired at all).
void bt_keyboard_unpair(void);

// Push PC keyboard LEDs (USB bitmap: NumLock=bit0, CapsLock=bit1, ...) to the keyboard.
void bt_keyboard_set_leds(uint8_t usb_leds);

// Toggle hexdump of every input report on the console.
void bt_keyboard_toggle_raw_log(void);

void bt_keyboard_print_status(void);

// Paired keyboard address as "AA:BB:CC:DD:EE:FF"; false if none.
bool bt_keyboard_address(char out[20]);

// Keyboard battery level in percent, -1 if not reported yet.
int bt_keyboard_battery(void);

// Keyboard's Bluetooth name (UTF-8), "" if not known yet.
const char *bt_keyboard_name(void);

// Seconds since the keyboard connected, -1 if not connected.
int bt_keyboard_connected_seconds(void);

#endif
