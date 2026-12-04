// Routes the translated keys to the USB computer or the Bluetooth device.

#include <stdio.h>
#include "pico/stdlib.h"
#include "bt_keyboard.h"
#include "bt_out.h"
#include "output.h"
#include "usb_hid.h"

#define USB_WAIT_MS 4000   // start-up: time for a computer to set up the USB port

static const uint8_t no_keys[6];

static out_target_t target = OUT_USB;
static bool switched;
static uint32_t switched_at_ms;

void out_keyboard(uint8_t modifiers, const uint8_t keys[6]) {
    if (target == OUT_BT) bt_out_keyboard(modifiers, keys);
    else usb_hid_keyboard(modifiers, keys);
}

void out_consumer(uint16_t usage) {
    if (target == OUT_BT) bt_out_consumer(usage);
    else usb_hid_consumer(usage);
}

const char *out_target_name(out_target_t t) {
    return t == OUT_BT ? "bt" : "usb";
}

void out_select(out_target_t t) {
    if (t == target) return;
    if (t == OUT_BT && !bt_out_paired()) {
        printf("No Bluetooth device paired: typing stays on USB (pair one with: host pair)\n");
        return;
    }
    // Nothing may stay pressed on the device we leave
    out_keyboard(0, no_keys);
    out_consumer(0);

    target = t;
    switched = true;
    switched_at_ms = to_ms_since_boot(get_absolute_time());
    printf("Typing goes to: %s\n", t == OUT_BT ? "Bluetooth device" : "USB computer");

    bt_keyboard_set_leds(out_leds());   // Caps Lock light of the new target
    if (t == OUT_BT) bt_out_connect();
}

out_target_t out_target(void) {
    return target;
}

uint32_t out_ms_since_switch(void) {
    if (!switched) return UINT32_MAX;
    return to_ms_since_boot(get_absolute_time()) - switched_at_ms;
}

uint8_t out_leds(void) {
    return target == OUT_BT ? bt_out_leds() : usb_hid_leds();
}

// The USB computer changed Caps Lock etc.
void usb_hid_leds_changed_cb(uint8_t leds) {
    if (target == OUT_USB) bt_keyboard_set_leds(leds);
}

void out_bt_leds_changed(uint8_t leds) {
    if (target == OUT_BT) bt_keyboard_set_leds(leds);
}

void out_task(void) {
    static bool checked;
    if (checked || to_ms_since_boot(get_absolute_time()) < USB_WAIT_MS) return;
    checked = true;
    if (!usb_hid_mounted() && bt_out_paired() && target == OUT_USB) {
        printf("No computer on USB: typing goes to the Bluetooth device\n");
        out_select(OUT_BT);
    }
}
