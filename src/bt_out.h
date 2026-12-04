#ifndef BT_OUT_H
#define BT_OUT_H

#include <stdbool.h>
#include <stdint.h>
#include "btstack.h"

// The dongle as a Bluetooth keyboard (+ media keys) for a second device: a computer,
// tablet or phone paired over Bluetooth, while the Apple keyboard stays connected to
// the dongle. Keys go there while the output target is OUT_BT (output.h).
// One device at a time: pairing another one replaces it.

typedef enum {
    BT_OUT_NONE,         // no device paired
    BT_OUT_PAIRING,      // visible as "AKB Dongle", waiting for a device to pair
    BT_OUT_IDLE,         // paired, not connected
    BT_OUT_CONNECTING,
    BT_OUT_CONNECTED,
} bt_out_status_t;

// Call after bt_keyboard_init() and before Bluetooth is powered on.
void bt_out_init(void);

bt_out_status_t bt_out_status(void);
const char *bt_out_status_name(bt_out_status_t status);
bool bt_out_paired(void);
bool bt_out_is_host(const bd_addr_t addr);

// Visible for 2 minutes; the next device that pairs becomes the Bluetooth device.
void bt_out_start_pairing(void);
bool bt_out_pairing(void);
// May addr pair now (answering its "confirm pairing" request)?
bool bt_out_accepts_pairing(const bd_addr_t addr);
// Forget the device and disconnect it.
void bt_out_unpair(void);
// Connect to the paired device if not connected (no-op if busy or tried a moment ago).
void bt_out_connect(void);

// Key state for the device (sent when connected; a key press also starts a connection).
void bt_out_keyboard(uint8_t modifiers, const uint8_t keys[6]);
void bt_out_consumer(uint16_t usage);
// Caps Lock etc. as set by the device (USB bitmap: NumLock=bit0, CapsLock=bit1, ...).
uint8_t bt_out_leds(void);

// Paired device address as "AA:BB:CC:DD:EE:FF"; false if none.
bool bt_out_address(char out[20]);
// Its Bluetooth name (UTF-8), "" if not known yet.
const char *bt_out_name(void);
// Seconds since it connected, -1 if not connected.
int bt_out_connected_seconds(void);
void bt_out_print_status(void);

#endif
