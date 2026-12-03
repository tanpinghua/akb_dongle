// USB side: TinyUSB device task, HID report queues, CDC console + stdio driver.
//
// Everything here runs from the single main loop (no interrupts call into it),
// so no locking is needed.

#include <stdio.h>
#include <string.h>
#include "tusb.h"
#include "pico/stdlib.h"
#include "pico/stdio/driver.h"
#include "pico/bootrom.h"
#include "usb_hid.h"

// --- report queues ------------------------------------------------------------

typedef struct {
    uint8_t modifiers;
    uint8_t keys[6];
} kbd_report_t;

#define KBD_QUEUE_LEN  64
#define CONS_QUEUE_LEN 16

static kbd_report_t kbd_queue[KBD_QUEUE_LEN];
static uint8_t kbd_head, kbd_tail;           // head == tail -> empty
static kbd_report_t kbd_last_queued;         // last state handed to the queue
static kbd_report_t kbd_current;             // latest state (for resync)
static bool kbd_resync;

static uint16_t cons_queue[CONS_QUEUE_LEN];
static uint8_t cons_head, cons_tail;
static uint16_t cons_last_queued;
static uint16_t cons_current;
static bool cons_resync;

static uint8_t leds;

static void kbd_push(const kbd_report_t *r) {
    uint8_t next = (uint8_t)((kbd_head + 1) % KBD_QUEUE_LEN);
    if (next == kbd_tail) {
        // Queue full (host not polling): drop and resync to the latest state later.
        kbd_resync = true;
        return;
    }
    kbd_queue[kbd_head] = *r;
    kbd_head = next;
}

static void cons_push(uint16_t usage) {
    uint8_t next = (uint8_t)((cons_head + 1) % CONS_QUEUE_LEN);
    if (next == cons_tail) {
        cons_resync = true;
        return;
    }
    cons_queue[cons_head] = usage;
    cons_head = next;
}

void usb_hid_keyboard(uint8_t modifiers, const uint8_t keys[6]) {
    kbd_report_t r = { .modifiers = modifiers };
    memcpy(r.keys, keys, 6);
    kbd_current = r;
    if (memcmp(&r, &kbd_last_queued, sizeof(r)) == 0) return;
    kbd_last_queued = r;
    kbd_push(&r);
}

void usb_hid_consumer(uint16_t usage) {
    cons_current = usage;
    if (usage == cons_last_queued) return;
    cons_last_queued = usage;
    cons_push(usage);
}

uint8_t usb_hid_leds(void) {
    return leds;
}

static bool queues_pending(void) {
    return kbd_head != kbd_tail || cons_head != cons_tail || kbd_resync || cons_resync;
}

static void clear_queues(void) {
    kbd_tail = kbd_head;
    cons_tail = cons_head;
}

static void hid_task(void) {
    if (!tud_mounted()) {
        // Nothing to send to; keep only the latest state for when we are mounted.
        if (queues_pending()) {
            clear_queues();
            kbd_resync = cons_resync = true;
        }
        return;
    }

    if (tud_suspended()) {
        if (queues_pending()) {
            // A key was pressed while the PC sleeps: ask it to wake up.
            // The keystrokes themselves are discarded (like a normal keyboard);
            // the current state is re-sent after resume.
            tud_remote_wakeup();
            clear_queues();
            kbd_resync = cons_resync = true;
        }
        return;
    }

    if (tud_hid_n_ready(USB_HID_ITF_KEYBOARD)) {
        if (kbd_tail != kbd_head) {
            kbd_report_t *r = &kbd_queue[kbd_tail];
            tud_hid_n_keyboard_report(USB_HID_ITF_KEYBOARD, 0, r->modifiers, r->keys);
            kbd_tail = (uint8_t)((kbd_tail + 1) % KBD_QUEUE_LEN);
        } else if (kbd_resync) {
            kbd_resync = false;
            kbd_last_queued = kbd_current;
            tud_hid_n_keyboard_report(USB_HID_ITF_KEYBOARD, 0, kbd_current.modifiers, kbd_current.keys);
        }
    }

    if (tud_hid_n_ready(USB_HID_ITF_CONSUMER)) {
        uint16_t usage;
        bool send = false;
        if (cons_tail != cons_head) {
            usage = cons_queue[cons_tail];
            cons_tail = (uint8_t)((cons_tail + 1) % CONS_QUEUE_LEN);
            send = true;
        } else if (cons_resync) {
            cons_resync = false;
            cons_last_queued = usage = cons_current;
            send = true;
        }
        if (send) tud_hid_n_report(USB_HID_ITF_CONSUMER, 0, &usage, sizeof(usage));
    }
}

// --- TinyUSB HID callbacks ------------------------------------------------------

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen) {
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                           const uint8_t *buffer, uint16_t bufsize) {
    if (instance == USB_HID_ITF_KEYBOARD && report_type == HID_REPORT_TYPE_OUTPUT && bufsize >= 1) {
        if (buffer[0] != leds) {
            leds = buffer[0];
            usb_hid_leds_changed_cb(leds);
        }
    }
}

void tud_resume_cb(void) {
    kbd_resync = cons_resync = true;
}

// --- CDC console ------------------------------------------------------------------

// Opening the console at 1200 baud reboots into the UF2 bootloader (used by flash.py).
void tud_cdc_line_coding_cb(uint8_t itf, const cdc_line_coding_t *coding) {
    if (coding->bit_rate == 1200) {
        reset_usb_boot(0, 0);
    }
}

static void cdc_out_chars(const char *buf, int len) {
    static bool at_line_start = true;
    if (!tud_inited()) return;
    // Never block: if the host isn't reading, TinyUSB overwrites/drops old output.
    // Every line is prefixed with the time since boot.
    while (len > 0) {
        if (at_line_start) {
            char stamp[16];
            uint32_t ms = to_ms_since_boot(get_absolute_time());
            int n = snprintf(stamp, sizeof(stamp), "[%5lu.%03lu] ",
                             (unsigned long)(ms / 1000), (unsigned long)(ms % 1000));
            tud_cdc_write(stamp, (uint32_t)n);
            at_line_start = false;
        }
        const char *nl = memchr(buf, '\n', (size_t)len);
        int chunk = nl ? (int)(nl - buf) + 1 : len;
        tud_cdc_write(buf, (uint32_t)chunk);
        if (nl) at_line_start = true;
        buf += chunk;
        len -= chunk;
    }
    tud_cdc_write_flush();
}

static void cdc_out_flush(void) {
    if (tud_inited()) tud_cdc_write_flush();
}

static stdio_driver_t cdc_stdio_driver = {
    .out_chars = cdc_out_chars,
    .out_flush = cdc_out_flush,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
    .crlf_enabled = true,
#endif
};

static void console_task(void) {
    while (tud_cdc_available()) {
        int c = tud_cdc_read_char();
        if (c >= 0) usb_console_command_cb((char)c);
    }
}

bool usb_console_open(void) {
    return tud_cdc_connected();
}

// --- drive mode ---------------------------------------------------------------------

static bool drive_mode;       // what the USB descriptors currently describe
static bool drive_target;     // requested mode
static enum { SW_IDLE, SW_WAIT_DISCONNECT, SW_WAIT_RECONNECT } sw_state;
static absolute_time_t sw_time;

bool usb_drive_mode(void) {
    return sw_state != SW_IDLE ? drive_target : drive_mode;
}

bool usb_descriptor_drive_mode(void) {
    return drive_mode;
}

void usb_set_drive_mode(bool on) {
    if (on == usb_drive_mode()) return;
    printf("%s USB drive\n", on ? "Showing" : "Hiding");
    drive_target = on;
    if (sw_state == SW_IDLE) {
        // Give pending console output 100 ms to reach the PC before detaching
        sw_state = SW_WAIT_DISCONNECT;
        sw_time = make_timeout_time_ms(100);
    }
}

static void drive_mode_task(void) {
    if (sw_state == SW_WAIT_DISCONNECT && time_reached(sw_time)) {
        // Detach; reattach with the other descriptor set after a pause so the
        // host notices and enumerates again.
        tud_disconnect();
        sw_state = SW_WAIT_RECONNECT;
        sw_time = make_timeout_time_ms(500);
    } else if (sw_state == SW_WAIT_RECONNECT && time_reached(sw_time)) {
        drive_mode = drive_target;
        sw_state = SW_IDLE;
        usb_msc_reset();
        tud_connect();
    }
}

// --- public -------------------------------------------------------------------------

void usb_hid_init(bool show_drive) {
    drive_mode = drive_target = show_drive;   // decided before the PC first sees us
    tusb_init();
    stdio_set_driver_enabled(&cdc_stdio_driver, true);
}

void usb_hid_task(void) {
    drive_mode_task();
    tud_task();
    hid_task();
    console_task();
    usb_msc_task();
}
