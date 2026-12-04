// Routes the translated keys to the USB computer or one of the Bluetooth devices.

#include <stdio.h>
#include "pico/stdlib.h"
#include "bt_keyboard.h"
#include "bt_out.h"
#include "output.h"
#include "usb_hid.h"

#define USB_WAIT_MS 4000   // start-up: time for a computer to set up the USB port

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

bool out_select(int t) {
    if (t != OUT_USB && !bt_out_paired(t)) {
        printf("No Bluetooth device %d paired: typing stays where it is (pair one with: host pair %d)\n", t, t);
        return false;
    }
    if (t == target) return true;
    // Nothing may stay pressed on the device we leave
    out_keyboard(0, no_keys);
    out_consumer(0);

    target = t;
    switched = true;
    switched_at_ms = to_ms_since_boot(get_absolute_time());
    if (t == OUT_USB) printf("Typing goes to: 1 (USB computer)\n");
    else printf("Typing goes to: %d (Bluetooth device %s)\n", t, bt_out_name(t));

    bt_keyboard_set_leds(out_leds());   // Caps Lock light of the new target
    if (t != OUT_USB) bt_out_connect(t);
    return true;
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
    if (checked || to_ms_since_boot(get_absolute_time()) < USB_WAIT_MS) return;
    checked = true;
    int dev = bt_out_first_paired();
    if (!usb_hid_mounted() && dev && target == OUT_USB) {
        printf("No computer on USB: typing goes to Bluetooth device %d\n", dev);
        out_select(dev);
    }
}
