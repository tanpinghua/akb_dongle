// The dongle as a Bluetooth keyboard for up to three more devices (devices 2-4).
// See bt_out.h; bt_demux.c shares the HID L2CAP channels with the keyboard side and
// hid_device_multi.c keeps one HID connection per device.

#include <stdio.h>
#include <string.h>
#include "btstack.h"
#include "btstack_tlv.h"
#include "bt_demux.h"
#include "bt_keyboard.h"
#include "bt_out.h"
#include "hid_device_multi.h"
#include "output.h"

#define NDEV                    (BT_OUT_LAST - BT_OUT_FIRST + 1)
#define TLV_TAG_HOST            0x42544831u   // 'BTH1', 'BTH2', 'BTH3': address of device 2, 3, 4
#define TLV_TAG_NAME            0x42544e31u   // 'BTN1', 'BTN2', 'BTN3': its Bluetooth name
#define PAIRING_TIMEOUT_MS      (120 * 1000)
#define CONNECT_RETRY_MS        10000         // after a failed connection (or the device hung up): wait
#define PENDING_MAX_MS          6000          // keys typed while connecting: send if not older than this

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

// Reports waiting for the radio. A quick press + release must not collapse into nothing,
// so every change is queued (like the USB side).
typedef struct {
    uint32_t t;                 // when it was typed
    uint8_t id;
    uint8_t len;
    uint8_t data[8];
} report_t;
#define QUEUE_LEN 64            // also holds what is typed while the device connects

typedef struct {
    bool paired;
    bd_addr_t addr;
    char name[41];
    uint16_t hid_cid;           // 0 = no connection (being) set up
    bool connected;
    bool disconnecting;         // we hung up, waiting for the "closed" event
    uint32_t connected_at_ms;
    uint32_t activity_ms;       // connected or last report sent
    bool failed;                // last connection failed or the device hung up...
    uint32_t failed_at_ms;      // ...at this time
    uint8_t leds;
    report_t queue[QUEUE_LEN];
    uint8_t q_head, q_tail;     // head == tail -> empty
    uint8_t kbd_state[8];       // modifiers, reserved, 6 keys
    uint8_t kbd_sent[8];        // last state queued (or dropped while not connected)
    uint16_t cons_state;
    uint16_t cons_sent;
} host_t;

static host_t hosts[NDEV];
static int pairing_dev;          // device number being paired, 0 = none
static bool fresh_pairing;       // a device completed pairing during the pairing window...
static bd_addr_t fresh_addr;     // ...this one

bool bt_out_valid(int dev) {
    return dev >= BT_OUT_FIRST && dev <= BT_OUT_LAST;
}

static host_t *host(int dev) {
    return &hosts[dev - BT_OUT_FIRST];
}

static int dev_of(const host_t *h) {
    return (int)(h - hosts) + BT_OUT_FIRST;
}

static host_t *host_for_cid(uint16_t cid) {
    if (!cid) return NULL;
    for (int i = 0; i < NDEV; i++) {
        if (hosts[i].hid_cid == cid) return &hosts[i];
    }
    return NULL;
}

static host_t *host_for_addr(const bd_addr_t addr) {
    for (int i = 0; i < NDEV; i++) {
        if (hosts[i].paired && bd_addr_cmp(hosts[i].addr, addr) == 0) return &hosts[i];
    }
    return NULL;
}

// --- settings storage -----------------------------------------------------------------

static void load_hosts(void) {
    const btstack_tlv_t *tlv;
    void *ctx;
    btstack_tlv_get_instance(&tlv, &ctx);
    if (!tlv) return;
    for (int i = 0; i < NDEV; i++) {
        hosts[i].paired = tlv->get_tag(ctx, TLV_TAG_HOST + i, hosts[i].addr, sizeof(bd_addr_t)) == (int)sizeof(bd_addr_t);
        int n = hosts[i].paired ? tlv->get_tag(ctx, TLV_TAG_NAME + i, (uint8_t *)hosts[i].name, sizeof(hosts[i].name) - 1) : 0;
        hosts[i].name[n > 0 ? n : 0] = 0;
    }
}

static void store_name(const host_t *h) {
    const btstack_tlv_t *tlv;
    void *ctx;
    btstack_tlv_get_instance(&tlv, &ctx);
    if (!tlv) return;
    uint32_t tag = TLV_TAG_NAME + (uint32_t)(h - hosts);
    if (h->paired && h->name[0]) tlv->store_tag(ctx, tag, (const uint8_t *)h->name, (uint32_t)strlen(h->name));
    else tlv->delete_tag(ctx, tag);
}

static void store_host(const host_t *h) {
    const btstack_tlv_t *tlv;
    void *ctx;
    btstack_tlv_get_instance(&tlv, &ctx);
    if (!tlv) return;
    uint32_t tag = TLV_TAG_HOST + (uint32_t)(h - hosts);
    if (h->paired) tlv->store_tag(ctx, tag, h->addr, sizeof(bd_addr_t));
    else tlv->delete_tag(ctx, tag);
    store_name(h);
}

// --- report queue -----------------------------------------------------------------------

static void clear_queue(host_t *h);

static void push(host_t *h, uint8_t id, const uint8_t *data, uint8_t len) {
    uint8_t next = (uint8_t)((h->q_head + 1) % QUEUE_LEN);
    if (next == h->q_tail) h->q_tail = (uint8_t)((h->q_tail + 1) % QUEUE_LEN);   // full: drop the oldest
    h->queue[h->q_head].t = btstack_run_loop_get_time_ms();
    h->queue[h->q_head].id = id;
    h->queue[h->q_head].len = len;
    memcpy(h->queue[h->q_head].data, data, len);
    h->q_head = next;
    if (h->connected) hidm_request_can_send_now_event(h->hid_cid);
}

static void send_next(host_t *h) {
    if (!h->connected || h->q_tail == h->q_head) return;
    report_t *r = &h->queue[h->q_tail];
    uint8_t msg[2 + sizeof(r->data)];
    msg[0] = 0xA1;                 // DATA | INPUT
    msg[1] = r->id;
    memcpy(&msg[2], r->data, r->len);
    hidm_send_interrupt_message(h->hid_cid, msg, (uint16_t)(2 + r->len));
    h->activity_ms = btstack_run_loop_get_time_ms();
    h->q_tail = (uint8_t)((h->q_tail + 1) % QUEUE_LEN);
    if (h->q_tail != h->q_head) hidm_request_can_send_now_event(h->hid_cid);
}

static void push_keyboard_state(host_t *h) {
    memcpy(h->kbd_sent, h->kbd_state, sizeof(h->kbd_sent));
    push(h, REPORT_ID_KEYBOARD, h->kbd_state, sizeof(h->kbd_state));
}

static void push_consumer_state(host_t *h) {
    h->cons_sent = h->cons_state;
    uint8_t d[2] = {(uint8_t)h->cons_state, (uint8_t)(h->cons_state >> 8)};
    push(h, REPORT_ID_CONSUMER, d, 2);
}

void bt_out_keyboard(int dev, uint8_t modifiers, const uint8_t keys[6]) {
    if (!bt_out_valid(dev)) return;
    host_t *h = host(dev);
    h->kbd_state[0] = modifiers;
    h->kbd_state[1] = 0;
    memcpy(&h->kbd_state[2], keys, 6);
    if (memcmp(h->kbd_state, h->kbd_sent, sizeof(h->kbd_sent)) == 0) return;
    if (!h->paired) {   // no device yet: nowhere to send it
        memcpy(h->kbd_sent, h->kbd_state, sizeof(h->kbd_sent));
        return;
    }
    // Not connected: keep it for when the device connects, and a key press connects
    bool pressed = modifiers & (uint8_t)~h->kbd_sent[0];
    for (int i = 0; i < 6 && !pressed; i++) pressed = keys[i] != 0;
    push_keyboard_state(h);
    if (!h->connected && pressed) bt_out_connect(dev, false);
}

void bt_out_consumer(int dev, uint16_t usage) {
    if (!bt_out_valid(dev)) return;
    host_t *h = host(dev);
    h->cons_state = usage;
    if (usage == h->cons_sent) return;
    if (!h->paired) {
        h->cons_sent = usage;
        return;
    }
    push_consumer_state(h);
    if (!h->connected && usage) bt_out_connect(dev, false);
}

uint8_t bt_out_leds(int dev) {
    return bt_out_valid(dev) ? host(dev)->leds : 0;
}

// --- HID callbacks ----------------------------------------------------------------------

static void set_leds(uint16_t cid, uint8_t value) {
    host_t *h = host_for_cid(cid);
    if (!h || value == h->leds) return;
    h->leds = value;
    out_bt_leds_changed(dev_of(h), value);
}

// Output report on the interrupt channel (report data without the ID)
static void on_report_data(uint16_t cid, hid_report_type_t type, uint16_t report_id, int size, uint8_t *report) {
    if (type == HID_REPORT_TYPE_OUTPUT && report_id == REPORT_ID_KEYBOARD && size >= 1) set_leds(cid, report[0]);
}

// SET_REPORT on the control channel (report starts with the ID)
static void on_set_report(uint16_t cid, hid_report_type_t type, int size, uint8_t *report) {
    if (type == HID_REPORT_TYPE_OUTPUT && size >= 2 && report[0] == REPORT_ID_KEYBOARD) set_leds(cid, report[1]);
}

// GET_REPORT: current state (data without the ID). Returns 1 = answered.
static int on_get_report(uint16_t cid, hid_report_type_t type, uint16_t report_id, int *out_size, uint8_t *out) {
    *out_size = 0;
    host_t *h = host_for_cid(cid);
    if (!h) return 1;
    if (type == HID_REPORT_TYPE_INPUT && report_id == REPORT_ID_KEYBOARD) {
        memcpy(out, h->kbd_state, sizeof(h->kbd_state));
        *out_size = sizeof(h->kbd_state);
    } else if (type == HID_REPORT_TYPE_INPUT && report_id == REPORT_ID_CONSUMER) {
        out[0] = (uint8_t)h->cons_state;
        out[1] = (uint8_t)(h->cons_state >> 8);
        *out_size = 2;
    }
    return 1;   // size 0 -> "unsupported request"
}

// --- the dongle's Bluetooth name ----------------------------------------------------------

// The name tells each device which number it is: "AKB Dongle (BT2)" while pairing device 2
// and while typing on it. Devices read it when they pair (and many again when they connect).
static const char *const local_names[] = { "AKB Dongle (BT2)", "AKB Dongle (BT3)", "AKB Dongle (BT4)" };
static int name_dev;   // device number the name shows now, 0 = plain "AKB Dongle"

static void update_name(void) {
    int dev = pairing_dev ? pairing_dev : bt_out_valid(out_target()) ? out_target() : 0;
    if (!dev || dev == name_dev) return;   // typing on USB: keep the last one
    name_dev = dev;
    gap_set_local_name(local_names[dev - BT_OUT_FIRST]);
}

// --- pairing ----------------------------------------------------------------------------

static void end_pairing(void) {
    if (!pairing_dev) return;
    pairing_dev = 0;
    update_name();
    btstack_run_loop_remove_timer(&pairing_timer);
    gap_discoverable_control(0);
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_DISPLAY_ONLY);   // back to bt_keyboard.c's setting
}

static void pairing_timeout(btstack_timer_source_t *ts) {
    (void)ts;
    printf("Bluetooth pairing: no device paired within 2 minutes, stopped.\n");
    end_pairing();
}

void bt_out_stop_pairing(void) {
    if (pairing_dev) printf("Bluetooth pairing for device %d stopped.\n", pairing_dev);
    end_pairing();
}

void bt_out_start_pairing(int dev) {
    if (!bt_out_valid(dev)) return;
    fresh_pairing = false;
    printf("Bluetooth pairing for device %d: on the other device, add a Bluetooth keyboard and choose "
           "\"AKB Dongle (BT%d)\" (within 2 minutes).\n", dev, dev);
    pairing_dev = dev;
    update_name();
    // The dongle can't show or type a code itself: "Just Works" pairing
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    gap_discoverable_control(1);
    btstack_run_loop_remove_timer(&pairing_timer);
    btstack_run_loop_set_timer_handler(&pairing_timer, pairing_timeout);
    btstack_run_loop_set_timer(&pairing_timer, PAIRING_TIMEOUT_MS);
    btstack_run_loop_add_timer(&pairing_timer);
}

int bt_out_pairing(void) {
    return pairing_dev;
}

bool bt_out_accepts_pairing(const bd_addr_t addr) {
    return pairing_dev && !bt_keyboard_is_keyboard(addr);
}

bool bt_out_is_host(const bd_addr_t addr) {
    return host_for_addr(addr) != NULL;
}

bt_demux_side_t bt_demux_side_for(const bd_addr_t addr) {
    if (bt_out_is_host(addr)) return BT_DEMUX_HOST;
    if (pairing_dev && !bt_keyboard_is_keyboard(addr)) return BT_DEMUX_HOST;
    return BT_DEMUX_KEYBOARD;
}

static void forget(host_t *h, bool drop_link_key, bool keep_target) {
    if (h->hid_cid) hidm_disconnect(h->hid_cid);
    if (drop_link_key) gap_drop_link_key_for_bd_addr(h->addr);
    clear_queue(h);
    h->paired = false;
    h->hid_cid = 0;
    h->connected = false;
    h->name[0] = 0;
    store_host(h);
    if (!keep_target) out_device_gone(dev_of(h));
}

// Device h removed the dongle from its Bluetooth list: forget it too and wait for a device
// to pair as that number (typing stays where it is)
static void device_forgot_us(host_t *h, const char *how) {
    int dev = dev_of(h);
    printf("Bluetooth device %d %s: forgetting it.\n", dev, how);
    forget(h, true, true);
    bt_out_start_pairing(dev);
}

void bt_out_unpair(int dev) {
    if (!bt_out_valid(dev)) return;
    if (pairing_dev == dev) end_pairing();
    host_t *h = host(dev);
    if (!h->paired) return;
    printf("Forgetting Bluetooth device %d: %s\n", dev, bd_addr_to_str(h->addr));
    forget(h, true, false);
}

// --- connection -------------------------------------------------------------------------

void bt_out_connect(int dev, bool now) {
    if (!bt_out_valid(dev)) return;
    update_name();   // before the device connects (and reads it)
    host_t *h = host(dev);
    if (!h->paired || h->hid_cid) return;
    uint32_t t = btstack_run_loop_get_time_ms();
    if (!now && h->failed && t - h->failed_at_ms < CONNECT_RETRY_MS) return;
    bd_addr_t a;
    bd_addr_copy(a, h->addr);
    uint8_t status = hidm_connect(a, &h->hid_cid);
    if (status == ERROR_CODE_SUCCESS) {
        printf("Connecting to Bluetooth device %d: %s...\n", dev, bd_addr_to_str(a));
    } else {
        printf("Bluetooth device %d: connect failed (0x%02x)\n", dev, status);
        h->hid_cid = 0;
        h->failed = true;
        h->failed_at_ms = t;
    }
}

void bt_out_disconnect(int dev) {
    if (!bt_out_valid(dev)) return;
    host_t *h = host(dev);
    if (!h->hid_cid || h->disconnecting) return;
    printf("Disconnecting Bluetooth device %d (not in use)\n", dev);
    h->disconnecting = true;
    hidm_disconnect(h->hid_cid);
}

uint32_t bt_out_ms_since_activity(int dev) {
    if (!bt_out_valid(dev)) return 0;
    return btstack_run_loop_get_time_ms() - host(dev)->activity_ms;
}

static void clear_queue(host_t *h) {
    h->q_head = h->q_tail = 0;
}

static void set_host_name(host_t *h, const char *name) {
    size_t n = 0;
    while (n < sizeof(h->name) - 1 && name[n]) {
        unsigned char c = (unsigned char)name[n];
        h->name[n++] = (c < 0x20 || c == 0x7f) ? '?' : (char)c;
    }
    if (name[n]) {   // don't cut a UTF-8 character in half
        while (n > 0 && ((unsigned char)name[n] & 0xC0) == 0x80) n--;
    }
    h->name[n] = 0;
}

// A new device paired (or a known one paired again) during the pairing window: it
// becomes device pairing_dev
static host_t *take_paired_device(const bd_addr_t addr, uint16_t cid) {
    host_t *h = host(pairing_dev);
    host_t *before = host_for_addr(addr);
    char name[sizeof(h->name)] = "";
    if (before && before != h) {
        // the same device moves to the new number
        printf("Bluetooth device %d moves to %d\n", dev_of(before), pairing_dev);
        memcpy(name, before->name, sizeof(name));
        if (before->hid_cid == cid) before->hid_cid = 0;
        before->connected = false;
        forget(before, false, false);
    }
    if (h->paired && bd_addr_cmp(h->addr, addr) != 0) {
        printf("Forgetting previous Bluetooth device %d: %s\n", pairing_dev, bd_addr_to_str(h->addr));
        if (h->hid_cid) hidm_disconnect(h->hid_cid);
        gap_drop_link_key_for_bd_addr(h->addr);
        h->name[0] = 0;
    } else if (!h->paired) {
        h->name[0] = 0;
    }
    if (name[0]) memcpy(h->name, name, sizeof(h->name));
    bd_addr_copy(h->addr, addr);
    h->paired = true;
    h->hid_cid = 0;
    h->connected = false;
    store_host(h);
    printf("Paired with Bluetooth device %d: %s\n", pairing_dev, bd_addr_to_str(addr));
    end_pairing();
    return h;
}

static void on_connection_opened(const uint8_t *packet) {
    uint8_t status = hid_subevent_connection_opened_get_status(packet);
    uint16_t cid = hid_subevent_connection_opened_get_hid_cid(packet);
    bd_addr_t addr;
    hid_subevent_connection_opened_get_bd_addr(packet, addr);

    if (status != ERROR_CODE_SUCCESS) {
        host_t *h = host_for_cid(cid);
        printf("Bluetooth device %d %s: connection failed (0x%02x)%s\n", h ? dev_of(h) : 0, bd_addr_to_str(addr),
               status, status == ERROR_CODE_PAGE_TIMEOUT ? " - device off or out of range" : "");
        if (h) {
            h->hid_cid = 0;
            h->failed = true;
            h->failed_at_ms = btstack_run_loop_get_time_ms();
            clear_queue(h);
            // It answered but no longer has the pairing: it removed the dongle from its list
            if (status == L2CAP_CONNECTION_PIN_OR_LINK_KEY_MISSING) device_forgot_us(h, "no longer has the pairing");
        }
        return;
    }
    host_t *h = host_for_addr(addr);
    bool fresh = pairing_dev && fresh_pairing && bd_addr_cmp(addr, fresh_addr) == 0;
    // While pairing number N, a device paired as another number that connects to us by
    // itself was picked on that device for N: it has one entry for the dongle (one Bluetooth
    // address for all numbers), so it reconnects instead of pairing again. It moves to N.
    bool other = pairing_dev && h && h != host(pairing_dev) && hid_subevent_connection_opened_get_incoming(packet);
    if (pairing_dev && (fresh || !h || other)) {
        h = take_paired_device(addr, cid);
    } else if (!h) {
        printf("Bluetooth device %s is not a paired one, disconnecting\n", bd_addr_to_str(addr));
        hidm_disconnect(cid);
        return;
    }

    if (h->hid_cid && h->hid_cid != cid) hidm_disconnect(h->hid_cid);   // keep one connection per device
    h->hid_cid = cid;
    h->connected = true;
    h->disconnecting = false;
    h->failed = false;
    h->connected_at_ms = h->activity_ms = btstack_run_loop_get_time_ms();
    printf("Bluetooth device %d connected: %s\n", dev_of(h), bd_addr_to_str(addr));
    gap_remote_name_request(h->addr, 1, 0);

    // Send what was typed while connecting (not if it was long ago), then the current state
    while (h->q_tail != h->q_head && h->connected_at_ms - h->queue[h->q_tail].t > PENDING_MAX_MS) {
        h->q_tail = (uint8_t)((h->q_tail + 1) % QUEUE_LEN);
    }
    push_keyboard_state(h);
    push_consumer_state(h);
}

static void hid_event(const uint8_t *packet) {
    uint16_t cid;
    host_t *h;
    switch (hci_event_hid_meta_get_subevent_code(packet)) {
        case HID_SUBEVENT_CONNECTION_OPENED:
            on_connection_opened(packet);
            break;
        case HID_SUBEVENT_VIRTUAL_CABLE_UNPLUG:   // the device removed us ("forget")
            h = host_for_cid(hid_subevent_virtual_cable_unplug_get_hid_cid(packet));
            if (h) device_forgot_us(h, "removed the dongle (unplug)");
            break;
        case HID_SUBEVENT_CONNECTION_CLOSED:
            cid = hid_subevent_connection_closed_get_hid_cid(packet);
            h = host_for_cid(cid);
            if (!h) break;
            printf("Bluetooth device %d disconnected\n", dev_of(h));
            if (!h->disconnecting) {   // the device hung up: don't call it straight back
                h->failed = true;
                h->failed_at_ms = btstack_run_loop_get_time_ms();
            }
            h->hid_cid = 0;
            h->connected = false;
            h->disconnecting = false;
            clear_queue(h);
            break;
        case HID_SUBEVENT_CAN_SEND_NOW:
            h = host_for_cid(hid_subevent_can_send_now_get_hid_cid(packet));
            if (h) send_next(h);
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
    host_t *h;
    switch (hci_event_packet_get_type(packet)) {
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) != HCI_STATE_WORKING) break;
            for (int i = 0; i < NDEV; i++) {   // they connect when typing goes to them
                if (!hosts[i].paired) continue;
                printf("Paired Bluetooth device %d: %s\n", dev_of(&hosts[i]), bd_addr_to_str(hosts[i].addr));
            }
            break;
        case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE:
            hci_event_remote_name_request_complete_get_bd_addr(packet, addr);
            h = host_for_addr(addr);
            if (h && hci_event_remote_name_request_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
                char before[sizeof(h->name)];
                memcpy(before, h->name, sizeof(before));
                set_host_name(h, hci_event_remote_name_request_complete_get_remote_name(packet));
                printf("Bluetooth device %d name: %s\n", dev_of(h), h->name);
                if (strcmp(before, h->name) != 0) store_name(h);   // flash only when it changed
            }
            break;
        case GAP_EVENT_PAIRING_COMPLETE:
            if (pairing_dev && gap_event_pairing_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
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
    load_hosts();

    // Show up as a keyboard to other devices (major class peripheral, minor keyboard)
    gap_set_class_of_device(0x000540);

    // Give up on a device that doesn't answer after 10 s (BTstack: 15 s). Phones listen for
    // calls every 1.28 or 2.56 s but sometimes not for several seconds (5 s was too short);
    // while calling a device that is off, nothing else can connect to us, so not longer
    gap_set_page_timeout(0x4000);

    hid_sdp_record_t params = {
        .hid_device_subclass = 0x2540,     // keyboard
        .hid_country_code = 33,            // US
        .hid_virtual_cable = 1,            // the device tells us when it removes us ("forget")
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
    hidm_init(false, sizeof(hid_descriptor), hid_descriptor);
    hidm_register_packet_handler(packet_handler);
    hidm_register_report_data_callback(on_report_data);
    hidm_register_set_report_callback(on_set_report);
    hidm_register_report_request_callback(on_get_report);

    hci_event_callback_registration.callback = &packet_handler;
    hci_add_event_handler(&hci_event_callback_registration);
}

bt_out_status_t bt_out_status(int dev) {
    if (!bt_out_valid(dev)) return BT_OUT_NONE;
    host_t *h = host(dev);
    if (pairing_dev == dev) return BT_OUT_PAIRING;
    if (!h->paired) return BT_OUT_NONE;
    if (h->connected) return BT_OUT_CONNECTED;
    if (h->hid_cid) return BT_OUT_CONNECTING;
    return BT_OUT_IDLE;
}

const char *bt_out_status_name(bt_out_status_t status) {
    static const char *const names[] = {"none", "pairing", "idle", "connecting", "connected"};
    return names[status];
}

bool bt_out_paired(int dev) {
    return bt_out_valid(dev) && host(dev)->paired;
}

int bt_out_first_paired(void) {
    for (int dev = BT_OUT_FIRST; dev <= BT_OUT_LAST; dev++) {
        if (host(dev)->paired) return dev;
    }
    return 0;
}

bool bt_out_address(int dev, char out[20]) {
    if (!bt_out_paired(dev)) return false;
    strcpy(out, bd_addr_to_str(host(dev)->addr));
    return true;
}

const char *bt_out_name(int dev) {
    return bt_out_valid(dev) ? host(dev)->name : "";
}

int bt_out_connected_seconds(int dev) {
    if (!bt_out_valid(dev) || !host(dev)->connected) return -1;
    return (int)((btstack_run_loop_get_time_ms() - host(dev)->connected_at_ms) / 1000);
}

void bt_out_print_status(void) {
    for (int dev = BT_OUT_FIRST; dev <= BT_OUT_LAST; dev++) {
        host_t *h = host(dev);
        printf("Bluetooth device %d: %s", dev, bt_out_status_name(bt_out_status(dev)));
        if (h->paired) printf(" %s %s", bd_addr_to_str(h->addr), h->name);
        printf("\n");
    }
    int t = out_target();
    if (t == OUT_USB) printf("Typing goes to: 1 (USB computer)\n");
    else printf("Typing goes to: %d (Bluetooth device)\n", t);
}
