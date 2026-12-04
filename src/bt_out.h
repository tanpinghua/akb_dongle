#ifndef BT_OUT_H
#define BT_OUT_H

#include <stdbool.h>
#include <stdint.h>
#include "btstack.h"

// The dongle as a Bluetooth keyboard (+ media keys) for up to three more devices:
// computers, tablets or phones paired over Bluetooth, while the Apple keyboard stays
// connected to the dongle. They are numbered like their shortcuts: devices 2, 3 and 4
// (Fn+2..Fn+4; Fn+1 is the USB computer). Keys go to the one selected in output.h, which
// connects it when selected and disconnects the others (so their on-screen keyboards
// work). Pairing a device for a number replaces the device there.

#define BT_OUT_FIRST 2
#define BT_OUT_LAST  4

typedef enum {
    BT_OUT_NONE,         // no device paired for this number
    BT_OUT_PAIRING,      // visible as "AKB Dongle", waiting for a device to pair for this number
    BT_OUT_IDLE,         // paired, not connected
    BT_OUT_CONNECTING,
    BT_OUT_CONNECTED,
} bt_out_status_t;

// Call after bt_keyboard_init() and before Bluetooth is powered on.
void bt_out_init(void);

bool bt_out_valid(int dev);   // BT_OUT_FIRST..BT_OUT_LAST
bt_out_status_t bt_out_status(int dev);
const char *bt_out_status_name(bt_out_status_t status);
bool bt_out_paired(int dev);
int bt_out_first_paired(void);              // lowest paired device number, 0 if none
bool bt_out_is_host(const bd_addr_t addr);  // one of the paired devices

// Visible for 2 minutes; the next device that pairs becomes device dev.
void bt_out_start_pairing(int dev);
int bt_out_pairing(void);                   // device number being paired, 0 if none
void bt_out_stop_pairing(void);
// May addr pair now (answering its "confirm pairing" request)?
bool bt_out_accepts_pairing(const bd_addr_t addr);
// Forget device dev and disconnect it.
void bt_out_unpair(int dev);
// Connect to device dev if not connected. now = false: not within 10 s after a failed
// connection (or after the device hung up).
void bt_out_connect(int dev, bool now);
// Hang up on device dev (it stays paired).
void bt_out_disconnect(int dev);
// Milliseconds since device dev connected or was last sent a key.
uint32_t bt_out_ms_since_activity(int dev);

// Key state for device dev (while it connects, kept and sent once it is connected; a key
// press also starts a connection).
void bt_out_keyboard(int dev, uint8_t modifiers, const uint8_t keys[6]);
void bt_out_consumer(int dev, uint16_t usage);
// Caps Lock etc. as set by device dev (USB bitmap: NumLock=bit0, CapsLock=bit1, ...).
uint8_t bt_out_leds(int dev);

// Device address as "AA:BB:CC:DD:EE:FF"; false if none.
bool bt_out_address(int dev, char out[20]);
// Its Bluetooth name (UTF-8), "" if not known yet.
const char *bt_out_name(int dev);
// Seconds since it connected, -1 if not connected.
int bt_out_connected_seconds(int dev);
void bt_out_print_status(void);

#endif
