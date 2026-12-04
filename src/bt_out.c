// The dongle as a Bluetooth keyboard for a second device (BTstack HID device).
// See bt_out.h; bt_demux.c shares the HID L2CAP channels with the keyboard side.

#include <stdio.h>
#include <string.h>
#include "btstack.h"
#include "btstack_tlv.h"
#include "bt_demux.h"
#include "bt_keyboard.h"
#include "bt_out.h"
#include "output.h"

#define TLV_TAG_HOST            0x42544831u   // 'BTH1': address of the paired device
#define PAIRING_TIMEOUT_MS      (120 * 1000)
#define CONNECT_RETRY_MS        5000          // don't page the device more often than this
#define FIRST_CONNECT_DELAY_MS  3000          // after power-up, let the keyboard reconnect first

#define REPORT_ID_KEYBOARD      1
#define REPORT_ID_CONSUMER      2

// Keyboard with LEDs (report 1) + consumer control / media keys (report 2)
static const uint8_t hid_descriptor[] = {
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x06,        // Usage (Keyboard)
    0xA1, 0x01,        // Collection (Application)
    0x85, REPORT_ID_KEYBOARD,
    0x05, 0x07,        //   Usage Page (Keyboard): modifiers
    0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x01,                               // reserved byte
    0x05, 0x08,        //   Usage Page (LEDs): Num, Caps, Scroll, Compose, Kana
    0x19, 0x01, 0x29, 0x05, 0x75, 0x01, 0x95, 0x05, 0x91, 0x02,
    0x75, 0x03, 0x95, 0x01, 0x91, 0x01,                               // LED padding
    0x05, 0x07,        //   Usage Page (Keyboard): 6 keys
    0x19, 0x00, 0x2A, 0xFF, 0x00, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x06, 0x81, 0x00,
    0xC0,              // End Collection
    0x05, 0x0C,        // Usage Page (Consumer)
    0x09, 0x01,        // Usage (Consumer Control)
    0xA1, 0x01,        // Collection (Application)
    0x85, REPORT_ID_CONSUMER,
    0x19, 0x00, 0x2A, 0xFF, 0x03, 0x15, 0x00, 0x26, 0xFF, 0x03, 0x75, 0x10, 0x95, 0x01, 0x81, 0x00,
    0xC0,              // End Collection
};

static uint8_t hid_service_buffer[300];
static uint8_t device_id_service_buffer[100];
static btstack_packet_callback_registration_t hci_event_callback_registration;
static btstack_timer_source_t pairing_timer;
static btstack_timer_source_t connect_timer;

static bool have_host;
static bd_addr_t host_addr;
static char host_name[41];
static bool host_pairing;
static bool fresh_pairing;       // a device completed pairing during the pairing window...
static bd_addr_t fresh_addr;     // ...this one

static uint16_t hid_cid;        // 0 = no connection (being) set up
static bool connected;
static uint32_t connected_at_ms;
static uint32_t last_connect_ms;
static bool tried_connect;
static uint8_t leds;

// Reports waiting for the radio. A quick press + release must not collapse into nothing,
// so every change is queued (like the USB side).
typedef struct {
    uint8_t id;
    uint8_t len;
    uint8_t data[8];
} report_t;
#define QUEUE_LEN 32
static report_t queue[QUEUE_LEN];
static uint8_t q_head, q_tail;   // head == tail -> empty

static uint8_t kbd_state[8];     // modifiers, reserved, 6 keys
static uint16_t cons_state;
static uint8_t kbd_sent[8];      // last state queued (or dropped while not connected)
static uint16_t cons_sent;

// --- settings storage -----------------------------------------------------------------

static void load_host(void) {
    const btstack_tlv_t *tlv;
    void *ctx;
    btstack_tlv_get_instance(&tlv, &ctx);
    if (tlv && tlv->get_tag(ctx, TLV_TAG_HOST, host_addr, sizeof(bd_addr_t)) == (int)sizeof(bd_addr_t)) {
        have_host = true;
    }
}

static void store_host(void) {
    const btstack_tlv_t *tlv;
    void *ctx;
    btstack_tlv_get_instance(&tlv, &ctx);
    if (!tlv) return;
    if (have_host) tlv->store_tag(ctx, TLV_TAG_HOST, host_addr, sizeof(bd_addr_t));
    else tlv->delete_tag(ctx, TLV_TAG_HOST);
}

// --- report queue -----------------------------------------------------------------------

static void push(uint8_t id, const uint8_t *data, uint8_t len) {
    uint8_t next = (uint8_t)((q_head + 1) % QUEUE_LEN);
    if (next == q_tail) q_tail = (uint8_t)((q_tail + 1) % QUEUE_LEN);   // full: drop the oldest
    queue[q_head].id = id;
    queue[q_head].len = len;
    memcpy(queue[q_head].data, data, len);
    q_head = next;
    if (connected) hid_device_request_can_send_now_event(hid_cid);
}

static void send_next(void) {
    if (!connected || q_tail == q_head) return;
    report_t *r = &queue[q_tail];
    uint8_t msg[2 + sizeof(r->data)];
    msg[0] = 0xA1;                 // DATA | INPUT
    msg[1] = r->id;
    memcpy(&msg[2], r->data, r->len);
    hid_device_send_interrupt_message(hid_cid, msg, (uint16_t)(2 + r->len));
    q_tail = (uint8_t)((q_tail + 1) % QUEUE_LEN);
    if (q_tail != q_head) hid_device_request_can_send_now_event(hid_cid);
}

static void push_keyboard_state(void) {
    memcpy(kbd_sent, kbd_state, sizeof(kbd_sent));
    push(REPORT_ID_KEYBOARD, kbd_state, sizeof(kbd_state));
}

static void push_consumer_state(void) {
    cons_sent = cons_state;
    uint8_t d[2] = {(uint8_t)cons_state, (uint8_t)(cons_state >> 8)};
    push(REPORT_ID_CONSUMER, d, 2);
}

void bt_out_keyboard(uint8_t modifiers, const uint8_t keys[6]) {
    kbd_state[0] = modifiers;
    kbd_state[1] = 0;
    memcpy(&kbd_state[2], keys, 6);
    if (memcmp(kbd_state, kbd_sent, sizeof(kbd_sent)) == 0) return;
    if (connected) {
        push_keyboard_state();
    } else {
        // Not connected: drop it, but a key press (re)connects, like a real keyboard
        bool pressed = modifiers & (uint8_t)~kbd_sent[0];
        for (int i = 0; i < 6 && !pressed; i++) pressed = keys[i] != 0;
        memcpy(kbd_sent, kbd_state, sizeof(kbd_sent));
        if (pressed) bt_out_connect();
    }
}

void bt_out_consumer(uint16_t usage) {
    cons_state = usage;
    if (usage == cons_sent) return;
    if (connected) {
        push_consumer_state();
    } else {
        cons_sent = usage;
        if (usage) bt_out_connect();
    }
}

uint8_t bt_out_leds(void) {
    return leds;
}

// --- HID callbacks ----------------------------------------------------------------------

static void set_leds(uint8_t value) {
    if (value == leds) return;
    leds = value;
    out_bt_leds_changed(leds);
}

// Output report on the interrupt channel (report data without the ID)
static void on_report_data(uint16_t cid, hid_report_type_t type, uint16_t report_id, int size, uint8_t *report) {
    if (type == HID_REPORT_TYPE_OUTPUT && report_id == REPORT_ID_KEYBOARD && size >= 1) set_leds(report[0]);
}

// SET_REPORT on the control channel (report starts with the ID)
static void on_set_report(uint16_t cid, hid_report_type_t type, int size, uint8_t *report) {
    if (type == HID_REPORT_TYPE_OUTPUT && size >= 2 && report[0] == REPORT_ID_KEYBOARD) set_leds(report[1]);
}

// GET_REPORT: current state (data without the ID). Returns 1 = answered.
static int on_get_report(uint16_t cid, hid_report_type_t type, uint16_t report_id, int *out_size, uint8_t *out) {
    *out_size = 0;
    if (type == HID_REPORT_TYPE_INPUT && report_id == REPORT_ID_KEYBOARD) {
        memcpy(out, kbd_state, sizeof(kbd_state));
        *out_size = sizeof(kbd_state);
    } else if (type == HID_REPORT_TYPE_INPUT && report_id == REPORT_ID_CONSUMER) {
        out[0] = (uint8_t)cons_state;
        out[1] = (uint8_t)(cons_state >> 8);
        *out_size = 2;
    }
    return 1;   // size 0 -> "unsupported request"
}

// --- pairing ----------------------------------------------------------------------------

static void end_pairing(void) {
    if (!host_pairing) return;
    host_pairing = false;
    btstack_run_loop_remove_timer(&pairing_timer);
    gap_discoverable_control(0);
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_DISPLAY_ONLY);   // back to bt_keyboard.c's setting
}

static void pairing_timeout(btstack_timer_source_t *ts) {
    (void)ts;
    printf("Bluetooth pairing: no device paired within 2 minutes, stopped.\n");
    end_pairing();
}

void bt_out_start_pairing(void) {
    fresh_pairing = false;
    printf("Bluetooth pairing: on the other device, add a Bluetooth keyboard and choose "
           "\"AKB Dongle\" (within 2 minutes).\n");
    host_pairing = true;
    // The dongle can't show or type a code itself: "Just Works" pairing
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    gap_discoverable_control(1);
    btstack_run_loop_remove_timer(&pairing_timer);
    btstack_run_loop_set_timer_handler(&pairing_timer, pairing_timeout);
    btstack_run_loop_set_timer(&pairing_timer, PAIRING_TIMEOUT_MS);
    btstack_run_loop_add_timer(&pairing_timer);
    // Only one device at a time: make room for the new one
    if (hid_cid) hid_device_disconnect(hid_cid);
}

bool bt_out_pairing(void) {
    return host_pairing;
}

bool bt_out_accepts_pairing(const bd_addr_t addr) {
    return host_pairing && !bt_keyboard_is_keyboard(addr);
}

bool bt_out_is_host(const bd_addr_t addr) {
    return have_host && bd_addr_cmp(addr, host_addr) == 0;
}

bt_demux_side_t bt_demux_side_for(const bd_addr_t addr) {
    if (bt_out_is_host(addr)) return BT_DEMUX_HOST;
    if (host_pairing && !bt_keyboard_is_keyboard(addr)) return BT_DEMUX_HOST;
    return BT_DEMUX_KEYBOARD;
}

void bt_out_unpair(void) {
    end_pairing();
    if (!have_host) return;
    printf("Forgetting Bluetooth device %s\n", bd_addr_to_str(host_addr));
    if (hid_cid) hid_device_disconnect(hid_cid);
    gap_drop_link_key_for_bd_addr(host_addr);
    have_host = false;
    host_name[0] = 0;
    store_host();
    if (out_target() == OUT_BT) out_select(OUT_USB);
}

// --- connection -------------------------------------------------------------------------

void bt_out_connect(void) {
    if (!have_host || hid_cid || host_pairing) return;
    uint32_t now = btstack_run_loop_get_time_ms();
    if (tried_connect && now - last_connect_ms < CONNECT_RETRY_MS) return;
    tried_connect = true;
    last_connect_ms = now;
    bd_addr_t a;
    bd_addr_copy(a, host_addr);
    uint8_t status = hid_device_connect(a, &hid_cid);
    if (status == ERROR_CODE_SUCCESS) {
        printf("Connecting to Bluetooth device %s...\n", bd_addr_to_str(a));
    } else {
        printf("Bluetooth device: connect failed (0x%02x)\n", status);
        hid_cid = 0;
    }
}

static void connect_timer_handler(btstack_timer_source_t *ts) {
    (void)ts;
    bt_out_connect();
}

static void set_host_name(const char *name) {
    size_t n = 0;
    while (n < sizeof(host_name) - 1 && name[n]) {
        unsigned char c = (unsigned char)name[n];
        host_name[n++] = (c < 0x20 || c == 0x7f) ? '?' : (char)c;
    }
    if (name[n]) {   // don't cut a UTF-8 character in half
        while (n > 0 && ((unsigned char)name[n] & 0xC0) == 0x80) n--;
    }
    host_name[n] = 0;
}

static void on_connection_opened(const uint8_t *packet) {
    uint8_t status = hid_subevent_connection_opened_get_status(packet);
    uint16_t cid = hid_subevent_connection_opened_get_hid_cid(packet);
    bd_addr_t addr;
    hid_subevent_connection_opened_get_bd_addr(packet, addr);

    if (status != ERROR_CODE_SUCCESS) {
        printf("Bluetooth device %s: connection failed (0x%02x)%s\n", bd_addr_to_str(addr), status,
               status == ERROR_CODE_PAGE_TIMEOUT ? " - device off or out of range" : "");
        if (cid == hid_cid) hid_cid = 0;
        return;
    }
    bool known = bt_out_is_host(addr);
    bool fresh = host_pairing && fresh_pairing && bd_addr_cmp(addr, fresh_addr) == 0;
    if (!host_pairing && !known) {
        printf("Bluetooth device %s is not the paired one, disconnecting\n", bd_addr_to_str(addr));
        hid_device_disconnect(cid);
        return;
    }
    if (host_pairing && known && !fresh) {
        // The old device reconnected (without pairing again) while pairing a new one:
        // one device at a time, so keep the slot free for the new one
        printf("Bluetooth pairing in progress, disconnecting %s\n", bd_addr_to_str(addr));
        hid_device_disconnect(cid);
        return;
    }
    if (host_pairing) {   // a new device, or the same one paired again
        if (have_host && !known) {
            printf("Forgetting previous Bluetooth device %s\n", bd_addr_to_str(host_addr));
            gap_drop_link_key_for_bd_addr(host_addr);
        }
        if (!known) host_name[0] = 0;
        bd_addr_copy(host_addr, addr);
        have_host = true;
        store_host();
        end_pairing();
        printf("Paired with Bluetooth device %s\n", bd_addr_to_str(addr));
    }

    hid_cid = cid;
    connected = true;
    connected_at_ms = btstack_run_loop_get_time_ms();
    printf("Bluetooth device connected: %s\n", bd_addr_to_str(addr));
    if (!host_name[0]) gap_remote_name_request(host_addr, 1, 0);

    // Start from the current state
    q_head = q_tail = 0;
    push_keyboard_state();
    push_consumer_state();
}

static void hid_event(const uint8_t *packet) {
    switch (hci_event_hid_meta_get_subevent_code(packet)) {
        case HID_SUBEVENT_CONNECTION_OPENED:
            on_connection_opened(packet);
            break;
        case HID_SUBEVENT_CONNECTION_CLOSED:
            // hid_device has a single connection and clears its id before sending this
            // event (the event's hid_cid is 0), so any "closed" event is ours.
            if (connected) printf("Bluetooth device disconnected\n");
            hid_cid = 0;
            connected = false;
            break;
        case HID_SUBEVENT_CAN_SEND_NOW:
            send_next();
            break;
        default:
            break;
    }
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;
    bd_addr_t addr;
    switch (hci_event_packet_get_type(packet)) {
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) != HCI_STATE_WORKING) break;
            if (have_host) {
                printf("Paired Bluetooth device: %s\n", bd_addr_to_str(host_addr));
                btstack_run_loop_set_timer_handler(&connect_timer, connect_timer_handler);
                btstack_run_loop_set_timer(&connect_timer, FIRST_CONNECT_DELAY_MS);
                btstack_run_loop_add_timer(&connect_timer);
            }
            break;
        case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE:
            hci_event_remote_name_request_complete_get_bd_addr(packet, addr);
            if (hci_event_remote_name_request_complete_get_status(packet) == ERROR_CODE_SUCCESS && bt_out_is_host(addr)) {
                set_host_name(hci_event_remote_name_request_complete_get_remote_name(packet));
                printf("Bluetooth device name: %s\n", host_name);
            }
            break;
        case GAP_EVENT_PAIRING_COMPLETE:
            if (host_pairing && gap_event_pairing_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
                gap_event_pairing_complete_get_bd_addr(packet, addr);
                if (!bt_keyboard_is_keyboard(addr)) {
                    bd_addr_copy(fresh_addr, addr);
                    fresh_pairing = true;
                }
            }
            break;
        case HCI_EVENT_HID_META:
            hid_event(packet);
            break;
        default:
            break;
    }
}

// --- public -------------------------------------------------------------------------------

void bt_out_init(void) {
    load_host();

    // Show up as a keyboard to other devices (major class peripheral, minor keyboard)
    gap_set_class_of_device(0x000540);

    hid_sdp_record_t params = {
        .hid_device_subclass = 0x2540,     // keyboard
        .hid_country_code = 33,            // US
        .hid_virtual_cable = 0,
        .hid_remote_wake = 1,
        .hid_reconnect_initiate = 1,
        .hid_normally_connectable = true,
        .hid_boot_device = false,
        .hid_ssr_host_max_latency = 1600,
        .hid_ssr_host_min_timeout = 3200,
        .hid_supervision_timeout = 3200,
        .hid_descriptor = hid_descriptor,
        .hid_descriptor_size = sizeof(hid_descriptor),
        .device_name = "AKB Dongle",
    };
    memset(hid_service_buffer, 0, sizeof(hid_service_buffer));
    hid_create_sdp_record(hid_service_buffer, sdp_create_service_record_handle(), &params);
    btstack_assert(de_get_len(hid_service_buffer) <= sizeof(hid_service_buffer));
    sdp_register_service(hid_service_buffer);

    // Device ID: the dongle's USB IDs (pid.codes test VID/PID), version 1.0
    device_id_create_sdp_record(device_id_service_buffer, sdp_create_service_record_handle(),
                                DEVICE_ID_VENDOR_ID_SOURCE_USB, 0x1209, 0x0001, 0x0100);
    btstack_assert(de_get_len(device_id_service_buffer) <= sizeof(device_id_service_buffer));
    sdp_register_service(device_id_service_buffer);

    bt_demux_begin(BT_DEMUX_HOST);
    hid_device_init(false, sizeof(hid_descriptor), hid_descriptor);
    hid_device_register_packet_handler(packet_handler);
    hid_device_register_report_data_callback(on_report_data);
    hid_device_register_set_report_callback(on_set_report);
    hid_device_register_report_request_callback(on_get_report);

    hci_event_callback_registration.callback = &packet_handler;
    hci_add_event_handler(&hci_event_callback_registration);
}

bt_out_status_t bt_out_status(void) {
    if (host_pairing) return BT_OUT_PAIRING;
    if (!have_host) return BT_OUT_NONE;
    if (connected) return BT_OUT_CONNECTED;
    if (hid_cid) return BT_OUT_CONNECTING;
    return BT_OUT_IDLE;
}

const char *bt_out_status_name(bt_out_status_t status) {
    static const char *const names[] = {"none", "pairing", "idle", "connecting", "connected"};
    return names[status];
}

bool bt_out_paired(void) {
    return have_host;
}

bool bt_out_address(char out[20]) {
    if (!have_host) return false;
    strcpy(out, bd_addr_to_str(host_addr));
    return true;
}

const char *bt_out_name(void) {
    return host_name;
}

int bt_out_connected_seconds(void) {
    if (!connected) return -1;
    return (int)((btstack_run_loop_get_time_ms() - connected_at_ms) / 1000);
}

void bt_out_print_status(void) {
    printf("Bluetooth device: %s", bt_out_status_name(bt_out_status()));
    if (have_host) printf(" %s %s", bd_addr_to_str(host_addr), host_name);
    printf("\nTyping goes to: %s\n", out_target() == OUT_BT ? "Bluetooth device" : "USB computer");
}
