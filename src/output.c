// Routes the translated keys to the USB computer or one of the Bluetooth devices.

#include <stdio.h>
#include "pico/stdlib.h"
#include "bt_keyboard.h"
#include "bt_out.h"
#include "output.h"
#include "usb_hid.h"

#define USB_WAIT_MS   4000    // start-up: time for a computer to set up the USB port
#define LINGER_MS     3000    // a Bluetooth device not typed on is disconnected after this
#define FAST_RETRY_MS 30000   // after a switch, retry a failed connection at once for this long

static const uint8_t no_keys[6];

static int target = OUT_USB;
static bool switched;
static uint32_t switched_at_ms;

void out_keyboard(uint8_t modifiers, const uint8_t keys[6]) {
    if (target == OUT_USB) usb_hid_keyboard(modifiers, keys);
    else bt_out_keyboard(target, modifiers, keys);
}

void out_consumer(uint16_t usage) {
    if (target == OUT_USB) usb_hid_consumer(usage);
    else bt_out_consumer(target, usage);
}

static bool has_device(int t) {
    return t == OUT_USB || bt_out_paired(t);
}

static void set_target(int t) {
    if (t == target) return;
    // Nothing may stay pressed on the device we leave
    out_keyboard(0, no_keys);
    out_consumer(0);

    target = t;
    switched = true;
    switched_at_ms = to_ms_since_boot(get_absolute_time());
    if (t == OUT_USB) printf("Typing goes to: 1 (USB computer)\n");
    else if (!has_device(t)) printf("Typing goes to: %d (no Bluetooth device yet)\n", t);
    else printf("Typing goes to: %d (Bluetooth device %s)\n", t, bt_out_name(t));
    bt_keyboard_set_leds(out_leds());   // Caps Lock light of the new target
}

bool out_select(int t) {
    if (t != OUT_USB && !bt_out_valid(t)) return false;
    // Any switch ends a pairing in progress. The same number again only ends it: that
    // number keeps (and connects to) the device it had, or stays empty.
    int was_pairing = bt_out_pairing();
    if (was_pairing) bt_out_stop_pairing();
    set_target(t);
    if (t == OUT_USB) return true;
    if (!has_device(t)) {
        if (was_pairing != t) bt_out_start_pairing(t);
    } else {
        bt_out_connect(t, true);
    }
    return true;
}

void out_device_gone(int dev) {
    if (dev == target) set_target(OUT_USB);
}

void out_pair(int t) {
    if (t == OUT_USB || !bt_out_valid(t)) return;
    bt_out_start_pairing(t);   // (again: restarts the 2 minutes)
}

bool out_waiting(void) {
    if (target == OUT_USB || !bt_out_paired(target)) return false;
    bt_out_status_t st = bt_out_status(target);
    return st == BT_OUT_IDLE || st == BT_OUT_CONNECTING;
}

int out_target(void) {
    return target;
}

uint32_t out_ms_since_switch(void) {
    if (!switched) return UINT32_MAX;
    return to_ms_since_boot(get_absolute_time()) - switched_at_ms;
}

uint8_t out_leds(void) {
    return target == OUT_USB ? usb_hid_leds() : bt_out_leds(target);
}

// The USB computer changed Caps Lock etc.
void usb_hid_leds_changed_cb(uint8_t leds) {
    if (target == OUT_USB) bt_keyboard_set_leds(leds);
}

void out_bt_leds_changed(int dev, uint8_t leds) {
    if (target == dev) bt_keyboard_set_leds(leds);
}

void out_task(void) {
    static bool checked;
    uint32_t now = to_ms_since_boot(get_absolute_time());

    if (!checked && now >= USB_WAIT_MS) {
        checked = true;
        int dev = bt_out_first_paired();
        if (!usb_hid_mounted() && dev && target == OUT_USB) {
            printf("No computer on USB: typing goes to Bluetooth device %d\n", dev);
            out_select(dev);
        }
    }

    // Typing goes to a paired device that isn't connected (off, out of range): stay on it
    // and keep trying (every 10 s after a failure), so it connects as soon as it is back
    // (right after a switch: at once, the device may just have missed the call)
    if (target != OUT_USB && bt_out_status(target) == BT_OUT_IDLE) {
        bt_out_connect(target, out_ms_since_switch() < FAST_RETRY_MS);
    }

    // The other Bluetooth devices: disconnect them a moment after their last key (also one
    // that connected by itself), so their own on-screen keyboards work
    for (int dev = BT_OUT_FIRST; dev <= BT_OUT_LAST; dev++) {
        if (dev != target && bt_out_status(dev) == BT_OUT_CONNECTED && bt_out_ms_since_activity(dev) >= LINGER_MS &&
            out_ms_since_switch() >= LINGER_MS) {
            bt_out_disconnect(dev);
        }
    }
}
