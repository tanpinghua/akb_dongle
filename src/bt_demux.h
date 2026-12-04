#ifndef BT_DEMUX_H
#define BT_DEMUX_H

#include "btstack.h"

// The dongle is a Bluetooth HID host (for the Apple keyboard, BTstack hid_host) and a
// Bluetooth HID device (a keyboard for a second computer, BTstack hid_device) at the
// same time. Both accept incoming connections on the HID L2CAP PSMs (0x11 control,
// 0x13 interrupt), but L2CAP allows only one service per PSM.
//
// The linker sends their l2cap_register_service() calls here (-Wl,--wrap, see
// CMakeLists.txt). One shared service is registered instead, and each incoming channel
// is handed to the side that bt_demux_side_for() picks for the remote device. Outgoing
// channels don't need this: BTstack gives them the creator's handler directly.

typedef enum {
    BT_DEMUX_KEYBOARD = 0,   // hid_host: the Apple keyboard
    BT_DEMUX_HOST     = 1,   // hid_device: the Bluetooth computer
    BT_DEMUX_COUNT
} bt_demux_side_t;

// Call right before hid_host_init() / hid_device_init(): the HID services they register
// belong to this side.
void bt_demux_begin(bt_demux_side_t side);

// Which side an incoming HID connection from addr goes to (implemented in bt_out.c).
bt_demux_side_t bt_demux_side_for(const bd_addr_t addr);

#endif
