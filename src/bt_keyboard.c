// Bluetooth Classic HID host for the keyboard (BTstack).
//
// - No paired keyboard: inquiry scan for devices with "keyboard" class of device,
//   connect to the first one found; legacy pairing uses a fixed PIN that the user
//   types on the keyboard followed by Enter.
// - Paired keyboard: accept its incoming connection (Apple keyboards reconnect by
//   themselves when a key is pressed) and also try a few outgoing reconnects after
//   boot / disconnect.

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "btstack.h"
#include "bt_demux.h"
#include "bt_keyboard.h"
#include "bt_out.h"
#include "keymap.h"

#define PAIRING_PIN              "0000"
#define INQUIRY_DURATION         8        // x 1.28 s
#define PAIRING_TIMEOUT_MS       (120 * 1000)
#define RECONNECT_ATTEMPTS       3
#define RECONNECT_DELAY_MS       2000

// Class of device: major class "peripheral" (0x05) with the keyboard bit (0x40)
#define COD_MAJOR_MASK           0x1F00
#define COD_MAJOR_PERIPHERAL     0x0500
#define COD_MINOR_KEYBOARD_BIT   0x0040

static btstack_packet_callback_registration_t hci_event_callback_registration;
static btstack_timer_source_t timer;
static uint8_t hid_descriptor_storage[512];

typedef enum {
    ST_OFF,
    ST_IDLE,
    ST_INQUIRY,
    ST_CONNECTING,
    ST_CONNECTED,
} state_t;

static state_t state = ST_OFF;
static bool have_keyboard;
static bd_addr_t keyboard_addr;

static bool pairing;
static uint32_t pairing_deadline_ms;
static bool candidate_found;
static bd_addr_t candidate_addr;

static bool pin_requested;   // between PIN request and pairing result

static int reconnect_left;
static uint16_t hid_cid;
static bool descriptor_ready;
static bool raw_log;
static int battery_percent = -1;   // from the keyboard's battery report, -1 = unknown
static char keyboard_name[41];     // from a remote name request, "" = unknown
static uint32_t connected_at_ms;

// Battery level: Apple keyboards report it only when asked (HID GET_REPORT), so ask
// shortly after connecting and then every few minutes. BTstack handles one control
// request at a time and shares that state with output (LED) reports, so LED changes
// wait while a request is outstanding.
#define BATTERY_FIRST_QUERY_MS   1500
#define BATTERY_QUERY_PERIOD_MS  (5 * 60 * 1000)
#define GET_REPORT_TIMEOUT_MS    2000
#define GET_REPORT_RETRY_MS      200
#define GET_REPORT_MAX_RETRIES   10
static btstack_timer_source_t battery_timer;
static uint16_t battery_report_id = HID_REPORT_ID_UNDEFINED;
static hid_report_type_t battery_report_type = HID_REPORT_TYPE_INPUT;  // where the descriptor declares it
static hid_report_type_t battery_query_type = HID_REPORT_TYPE_INPUT;   // what we ask for (Apple: feature)
static bool have_battery_report;
static bool get_report_pending;
static int get_report_retries;
static bool leds_dirty;

// Current physical keyboard state (merged from all report IDs)
static uint8_t cur_modifiers;
static uint8_t cur_keys[6];
static int cur_num_keys;
static bool cur_fn;
static uint16_t cur_consumer;

// Output (LED) report layout from the keyboard's HID descriptor
static uint16_t led_report_id = HID_REPORT_ID_UNDEFINED;
static uint8_t led_report_len;
static int16_t led_bit_pos[5];  // NumLock, CapsLock, ScrollLock, Compose, Kana; -1 = absent
static uint8_t led_report[8];

// -----------------------------------------------------------------------------

static void schedule(uint32_t delay_ms);

static void reset_key_state(void) {
    cur_modifiers = 0;
    memset(cur_keys, 0, sizeof(cur_keys));
    cur_num_keys = 0;
    cur_fn = false;
    cur_consumer = 0;
    keymap_release_all();
}

// The stored pairing that isn't the Bluetooth device's (bt_out.c) is the keyboard.
static bool load_stored_keyboard(void) {
    btstack_link_key_iterator_t it;
    bd_addr_t addr;
    link_key_t key;
    link_key_type_t type;
    bool found = false;
    if (!gap_link_key_iterator_init(&it)) return false;
    while (gap_link_key_iterator_get_next(&it, addr, key, &type)) {
        if (!found && !bt_out_is_host(addr)) {
            bd_addr_copy(keyboard_addr, addr);
            found = true;
        }
    }
    gap_link_key_iterator_done(&it);
    return found;
}

static void start_inquiry(void) {
    candidate_found = false;
    state = ST_INQUIRY;
    printf("Searching for a keyboard in pairing mode...\n");
    gap_inquiry_start(INQUIRY_DURATION);
}

static void connect_to(const bd_addr_t addr) {
    bd_addr_t a;
    bd_addr_copy(a, addr);
    uint8_t status = hid_host_connect(a, HID_PROTOCOL_MODE_REPORT, &hid_cid);
    if (status == ERROR_CODE_SUCCESS) {
        state = ST_CONNECTING;
        printf("Connecting to %s...\n", bd_addr_to_str(a));
    } else {
        printf("hid_host_connect failed: 0x%02x\n", status);
        state = ST_IDLE;
        hid_cid = 0;
        schedule(RECONNECT_DELAY_MS);
    }
}

// Decide what to do when nothing is going on.
static void next_action(void) {
    if (state != ST_IDLE) return;

    if (pairing && have_keyboard && (int32_t)(btstack_run_loop_get_time_ms() - pairing_deadline_ms) > 0) {
        printf("Pairing timed out, going back to the paired keyboard.\n");
        pairing = false;
        reconnect_left = RECONNECT_ATTEMPTS;
    }

    if (pairing) {
        start_inquiry();
    } else if (have_keyboard && reconnect_left > 0) {
        reconnect_left--;
        connect_to(keyboard_addr);
    } else if (have_keyboard) {
        printf("Waiting for the keyboard to connect (press a key on it).\n");
    }
    // else: unpaired and not pairing - nothing to do
}

static void timer_handler(btstack_timer_source_t *ts) {
    (void)ts;
    next_action();
}

static void schedule(uint32_t delay_ms) {
    btstack_run_loop_remove_timer(&timer);
    btstack_run_loop_set_timer_handler(&timer, timer_handler);
    btstack_run_loop_set_timer(&timer, delay_ms);
    btstack_run_loop_add_timer(&timer);
}

// --- HID descriptor / reports ------------------------------------------------------

static void lookup_leds(void) {
    const uint8_t *desc = hid_descriptor_storage_get_descriptor_data(hid_cid);
    uint16_t desc_len = hid_descriptor_storage_get_descriptor_len(hid_cid);

    for (int i = 0; i < 5; i++) led_bit_pos[i] = -1;
    led_report_len = 0;
    led_report_id = HID_REPORT_ID_UNDEFINED;

    btstack_hid_usage_iterator_t it;
    btstack_hid_usage_iterator_init(&it, desc, desc_len, HID_REPORT_TYPE_OUTPUT);
    while (btstack_hid_usage_iterator_has_more(&it)) {
        btstack_hid_usage_item_t item;
        btstack_hid_usage_iterator_get_item(&it, &item);
        if (item.usage_page == HID_USAGE_PAGE_LED && item.usage >= 1 && item.usage <= 5) {
            led_report_id = item.report_id;
            led_bit_pos[item.usage - 1] = (int16_t)item.bit_pos;
        }
    }
    if (led_bit_pos[1] >= 0 || led_bit_pos[0] >= 0) {
        int len = btstack_hid_get_report_size_for_id(led_report_id, HID_REPORT_TYPE_OUTPUT, desc, desc_len);
        if (len > 0 && len <= (int)sizeof(led_report)) led_report_len = (uint8_t)len;
    }
    printf("Keyboard LED output report: id=%d len=%u caps_bit=%d\n",
           led_report_id == HID_REPORT_ID_UNDEFINED ? -1 : (int)led_report_id,
           led_report_len, led_bit_pos[1]);
}

// Where the battery level lives: an input report on Apple keyboards, maybe a feature report elsewhere
static void lookup_battery(void) {
    const uint8_t *desc = hid_descriptor_storage_get_descriptor_data(hid_cid);
    uint16_t desc_len = hid_descriptor_storage_get_descriptor_len(hid_cid);
    static const hid_report_type_t types[] = {HID_REPORT_TYPE_INPUT, HID_REPORT_TYPE_FEATURE};

    have_battery_report = false;
    for (unsigned t = 0; t < 2 && !have_battery_report; t++) {
        btstack_hid_usage_iterator_t it;
        btstack_hid_usage_iterator_init(&it, desc, desc_len, types[t]);
        while (btstack_hid_usage_iterator_has_more(&it)) {
            btstack_hid_usage_item_t item;
            btstack_hid_usage_iterator_get_item(&it, &item);
            if (item.usage_page == 0x06 && item.usage == 0x20) {   // Generic Device Controls / Battery Strength
                battery_report_id = item.report_id;
                battery_report_type = battery_query_type = types[t];
                have_battery_report = true;
                break;
            }
        }
    }
}

static void battery_schedule(uint32_t delay_ms) {
    btstack_run_loop_remove_timer(&battery_timer);
    btstack_run_loop_set_timer(&battery_timer, delay_ms);
    btstack_run_loop_add_timer(&battery_timer);
}

static void battery_stop(void) {
    btstack_run_loop_remove_timer(&battery_timer);
    get_report_pending = false;
    leds_dirty = false;
}

static void send_leds(void);

static void battery_timer_handler(btstack_timer_source_t *ts) {
    (void)ts;
    if (state != ST_CONNECTED || !descriptor_ready || !have_battery_report) return;

    if (get_report_pending) {
        // No answer in time: carry on, try again next period
        get_report_pending = false;
        if (leds_dirty) send_leds();
        battery_schedule(BATTERY_QUERY_PERIOD_MS);
        return;
    }
    if (hid_host_send_get_report(hid_cid, battery_query_type, battery_report_id) == ERROR_CODE_SUCCESS) {
        get_report_pending = true;
        get_report_retries = 0;
        battery_schedule(GET_REPORT_TIMEOUT_MS);
    } else if (++get_report_retries < GET_REPORT_MAX_RETRIES) {
        battery_schedule(GET_REPORT_RETRY_MS);   // busy sending an LED report: try again shortly
    } else {
        get_report_retries = 0;
        battery_schedule(BATTERY_QUERY_PERIOD_MS);
    }
}

static uint8_t pending_usb_leds;

static void send_leds(void) {
    if (state != ST_CONNECTED || !descriptor_ready || led_report_len == 0) return;
    if (get_report_pending) {   // sent when the battery answer arrives
        leds_dirty = true;
        return;
    }
    leds_dirty = false;
    memset(led_report, 0, sizeof(led_report));
    for (int i = 0; i < 5; i++) {
        int pos = led_bit_pos[i];
        if (pos >= 0 && (pending_usb_leds & (1u << i)) && (pos >> 3) < led_report_len) {
            led_report[pos >> 3] |= (uint8_t)(1u << (pos & 7));
        }
    }
    hid_host_send_report(hid_cid, led_report_id, led_report, led_report_len);
}

void bt_keyboard_set_leds(uint8_t usb_leds) {
    pending_usb_leds = usb_leds;
    send_leds();
}

static bool is_fn_usage(uint16_t page, uint16_t usage) {
    // Apple puts Fn in a vendor page with usage 0x03 (see Linux hid-apple)
    return usage == 0x03 && (page == 0x00FF || page == 0xFF00 || page == 0xFF01);
}

// report = report ID (if the keyboard uses IDs) followed by the report data
static void parse_report(hid_report_type_t type, const uint8_t *report, uint16_t len) {
    if (raw_log) {
        printf("%s: ", type == HID_REPORT_TYPE_INPUT ? "in" : "feature");
        for (int i = 0; i < len; i++) printf("%02x ", report[i]);
        printf("\n");
    }

    bool saw_keyboard = false, saw_fn = false, saw_consumer = false;
    uint8_t modifiers = 0;
    uint8_t keys[6] = {0};
    int num_keys = 0;
    bool fn = false;
    uint16_t consumer = 0;

    if (descriptor_ready) {
        btstack_hid_parser_t parser;
        btstack_hid_parser_init(&parser,
                                hid_descriptor_storage_get_descriptor_data(hid_cid),
                                hid_descriptor_storage_get_descriptor_len(hid_cid),
                                type, report, len);
        while (btstack_hid_parser_has_more(&parser)) {
            uint16_t page, usage;
            int32_t value;
            btstack_hid_parser_get_field(&parser, &page, &usage, &value);
            if (page == HID_USAGE_PAGE_KEYBOARD) {
                saw_keyboard = true;
                if (usage >= 0xE0 && usage <= 0xE7) {
                    if (value) modifiers |= (uint8_t)(1u << (usage - 0xE0));
                } else if (usage != 0 && value && num_keys < 6) {
                    keys[num_keys++] = (uint8_t)usage;
                }
            } else if (page == HID_USAGE_PAGE_CONSUMER) {
                saw_consumer = true;
                if (usage != 0 && value) consumer = usage;
            } else if (page == 0x06 && usage == 0x20) {
                // Generic Device Controls / Battery Strength (Apple report 0x47)
                if (value != battery_percent) {
                    battery_percent = value;
                    printf("Keyboard battery: %d%%\n", battery_percent);
                }
            } else if (is_fn_usage(page, usage)) {
                saw_fn = true;
                fn = value != 0;
            }
        }
    } else if (type == HID_REPORT_TYPE_INPUT && len >= 9 && report[0] == 0x01) {
        // No descriptor yet: assume boot-style keyboard report with ID 1
        saw_keyboard = true;
        modifiers = report[1];
        for (int i = 0; i < 6; i++) {
            if (report[3 + i]) keys[num_keys++] = report[3 + i];
        }
    }

    if (saw_keyboard) {
        cur_modifiers = modifiers;
        memcpy(cur_keys, keys, sizeof(cur_keys));
        cur_num_keys = num_keys;
    }
    if (saw_fn) cur_fn = fn;
    if (saw_consumer) cur_consumer = consumer;

    if (saw_keyboard || saw_fn || saw_consumer) {
        keymap_update(cur_modifiers, cur_keys, cur_num_keys, cur_fn, cur_consumer);
    }
}

static void handle_input_report(const uint8_t *report, uint16_t len) {
    // report[0] is the HID transaction header: 0xA1 = DATA | INPUT
    if (len < 2 || report[0] != 0xA1) return;
    parse_report(HID_REPORT_TYPE_INPUT, report + 1, len - 1);
}

static void set_keyboard_name(const char *name) {
    size_t n = 0;
    while (n < sizeof(keyboard_name) - 1 && name[n]) {
        unsigned char c = (unsigned char)name[n];
        keyboard_name[n++] = (c < 0x20 || c == 0x7f) ? '?' : (char)c;
    }
    // don't cut a UTF-8 character in half
    if (name[n]) {
        while (n > 0 && ((unsigned char)name[n] & 0xC0) == 0x80) n--;
    }
    keyboard_name[n] = 0;
}

// --- events ------------------------------------------------------------------------------

static void on_connection_opened(const uint8_t *packet) {
    uint8_t status = hid_subevent_connection_opened_get_status(packet);
    uint16_t cid = hid_subevent_connection_opened_get_hid_cid(packet);
    bd_addr_t addr;
    hid_subevent_connection_opened_get_bd_addr(packet, addr);

    // An outgoing attempt can race with the keyboard's own incoming connection;
    // only the connection we are currently tracking counts.
    if (cid != hid_cid) {
        if (status != ERROR_CODE_SUCCESS) return;   // stale attempt failed: ignore
        if (state == ST_CONNECTED) {                // duplicate link: drop it
            hid_host_disconnect(cid);
            return;
        }
        hid_cid = cid;                              // otherwise adopt it
    }

    if (status != ERROR_CODE_SUCCESS) {
        printf("Connection to %s failed: 0x%02x%s\n", bd_addr_to_str(addr), status,
               status == ERROR_CODE_AUTHENTICATION_FAILURE ? " (authentication failure: wrong PIN, or keyboard paired elsewhere)" : "");
        hid_cid = 0;
        state = ST_IDLE;
        schedule(pairing ? 500 : RECONNECT_DELAY_MS);
        return;
    }

    if (!pairing && !have_keyboard) {
        // Unpaired while this connection was being set up
        printf("Dropping connection to %s (unpaired)\n", bd_addr_to_str(addr));
        hid_host_disconnect(cid);
        return;
    }

    hid_cid = cid;
    state = ST_CONNECTED;
    descriptor_ready = false;
    reconnect_left = 0;
    reset_key_state();

    if (pairing) {
        if (have_keyboard && bd_addr_cmp(addr, keyboard_addr) != 0) {
            printf("Forgetting previous keyboard %s\n", bd_addr_to_str(keyboard_addr));
            gap_drop_link_key_for_bd_addr(keyboard_addr);
        }
        pairing = false;
        printf("Paired with keyboard %s\n", bd_addr_to_str(addr));
    }
    if (!have_keyboard || bd_addr_cmp(addr, keyboard_addr) != 0) {
        battery_percent = -1;
        keyboard_name[0] = 0;
    }
    bd_addr_copy(keyboard_addr, addr);
    have_keyboard = true;
    connected_at_ms = btstack_run_loop_get_time_ms();
    printf("Keyboard connected: %s\n", bd_addr_to_str(addr));
}

static void hid_event(const uint8_t *packet, uint16_t size) {
    switch (hci_event_hid_meta_get_subevent_code(packet)) {
        case HID_SUBEVENT_INCOMING_CONNECTION: {
            uint16_t cid = hid_subevent_incoming_connection_get_hid_cid(packet);
            bd_addr_t addr;
            hid_subevent_incoming_connection_get_address(packet, addr);
            bool known = have_keyboard && bd_addr_cmp(addr, keyboard_addr) == 0;
            if (hid_subevent_incoming_connection_get_status(packet) != ERROR_CODE_SUCCESS) break;
            if ((known || pairing) && state != ST_CONNECTED) {
                printf("Incoming connection from %s, accepting\n", bd_addr_to_str(addr));
                if (state == ST_INQUIRY) gap_inquiry_stop();
                hid_cid = cid;
                state = ST_CONNECTING;
                hid_host_accept_connection(cid, HID_PROTOCOL_MODE_REPORT);
            } else {
                printf("Incoming connection from %s, declining\n", bd_addr_to_str(addr));
                hid_host_decline_connection(cid);
            }
            break;
        }

        case HID_SUBEVENT_CONNECTION_OPENED:
            on_connection_opened(packet);
            break;

        case HID_SUBEVENT_DESCRIPTOR_AVAILABLE: {
            if (hid_subevent_descriptor_available_get_hid_cid(packet) != hid_cid) break;
            uint8_t status = hid_subevent_descriptor_available_get_status(packet);
            if (status == ERROR_CODE_SUCCESS) {
                descriptor_ready = true;
                printf("HID descriptor (%u bytes):\n", hid_descriptor_storage_get_descriptor_len(hid_cid));
                printf_hexdump(hid_descriptor_storage_get_descriptor_data(hid_cid),
                               hid_descriptor_storage_get_descriptor_len(hid_cid));
                lookup_leds();
                send_leds();
                lookup_battery();
                if (have_battery_report) battery_schedule(BATTERY_FIRST_QUERY_MS);
                if (!keyboard_name[0]) gap_remote_name_request(keyboard_addr, 1, 0);
                printf("Ready - start typing.\n");
            } else {
                printf("HID descriptor not available (0x%02x), using boot report fallback\n", status);
            }
            break;
        }

        case HID_SUBEVENT_REPORT:
            if (hid_subevent_report_get_hid_cid(packet) != hid_cid) break;
            handle_input_report(hid_subevent_report_get_report(packet),
                                hid_subevent_report_get_report_len(packet));
            break;

        case HID_SUBEVENT_GET_REPORT_RESPONSE: {
            if (hid_subevent_get_report_response_get_hid_cid(packet) != hid_cid || !get_report_pending) break;
            get_report_pending = false;
            uint8_t hs = hid_subevent_get_report_response_get_handshake_status(packet);
            if (leds_dirty) send_leds();
            if (hs == HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL) {
                // Same layout as declared in the descriptor, whatever type we asked for
                parse_report(battery_report_type, hid_subevent_get_report_response_get_report(packet),
                             hid_subevent_get_report_response_get_report_len(packet));
            } else if (battery_query_type == HID_REPORT_TYPE_INPUT) {
                // Apple's aluminium keyboards declare the battery as an input report but only
                // answer a feature-report request for it (Linux: HID_BATTERY_QUIRK_FEATURE)
                battery_query_type = HID_REPORT_TYPE_FEATURE;
                battery_schedule(100);
                break;
            } else {
                printf("Keyboard refused battery query (handshake %u)\n", hs);
            }
            battery_schedule(BATTERY_QUERY_PERIOD_MS);
            break;
        }

        case HID_SUBEVENT_SET_PROTOCOL_RESPONSE:
            if (hid_subevent_set_protocol_response_get_handshake_status(packet) != HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL) {
                printf("Set protocol failed\n");
            }
            break;

        case HID_SUBEVENT_CONNECTION_CLOSED:
            if (hid_subevent_connection_closed_get_hid_cid(packet) != hid_cid) break;
            printf("Keyboard disconnected\n");
            hid_cid = 0;
            descriptor_ready = false;
            battery_stop();
            state = ST_IDLE;
            reset_key_state();
            reconnect_left = RECONNECT_ATTEMPTS;
            schedule(RECONNECT_DELAY_MS);
            break;

        default:
            break;
    }
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel;
    if (packet_type != HCI_EVENT_PACKET) return;

    bd_addr_t addr;
    switch (hci_event_packet_get_type(packet)) {
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) != HCI_STATE_WORKING) break;
            gap_local_bd_addr(addr);
            printf("Bluetooth up, local address %s\n", bd_addr_to_str(addr));
            state = ST_IDLE;
            have_keyboard = load_stored_keyboard();
            if (have_keyboard) {
                printf("Paired keyboard: %s\n", bd_addr_to_str(keyboard_addr));
                reconnect_left = RECONNECT_ATTEMPTS;
            } else {
                printf("No paired keyboard.\n");
                pairing = true;
            }
            next_action();
            break;

        case GAP_EVENT_INQUIRY_RESULT: {
            if (state != ST_INQUIRY || candidate_found) break;
            uint32_t cod = gap_event_inquiry_result_get_class_of_device(packet);
            gap_event_inquiry_result_get_bd_addr(packet, addr);
            if ((cod & COD_MAJOR_MASK) == COD_MAJOR_PERIPHERAL && (cod & COD_MINOR_KEYBOARD_BIT)) {
                char name[64] = "";
                if (gap_event_inquiry_result_get_name_available(packet)) {
                    int n = gap_event_inquiry_result_get_name_len(packet);
                    if (n > (int)sizeof(name) - 1) n = sizeof(name) - 1;
                    memcpy(name, gap_event_inquiry_result_get_name(packet), n);
                    name[n] = 0;
                }
                printf("Found keyboard %s (CoD 0x%06" PRIx32 ") %s\n", bd_addr_to_str(addr), cod, name);
                candidate_found = true;
                bd_addr_copy(candidate_addr, addr);
                gap_inquiry_stop();
            }
            break;
        }

        case GAP_EVENT_INQUIRY_COMPLETE:
            if (state != ST_INQUIRY) break;
            state = ST_IDLE;
            if (candidate_found && pairing) {
                connect_to(candidate_addr);
            } else {
                schedule(100);
            }
            break;

        case GAP_EVENT_PAIRING_STARTED:
            gap_event_pairing_started_get_bd_addr(packet, addr);
            printf("Pairing started with %s (%s)\n", bd_addr_to_str(addr),
                   gap_event_pairing_started_get_ssp(packet) ? "SSP" : "legacy PIN");
            break;

        case GAP_EVENT_PAIRING_COMPLETE: {
            uint8_t status = gap_event_pairing_complete_get_status(packet);
            pin_requested = false;
            gap_event_pairing_complete_get_bd_addr(packet, addr);
            printf("Pairing with %s %s (0x%02x)%s\n", bd_addr_to_str(addr),
                   status == ERROR_CODE_SUCCESS ? "succeeded" : "FAILED", status,
                   status == ERROR_CODE_LMP_RESPONSE_TIMEOUT_LL_RESPONSE_TIMEOUT ? " - PIN not entered in time" :
                   status == ERROR_CODE_AUTHENTICATION_FAILURE ? " - wrong PIN" : "");
            break;
        }

        case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE:
            hci_event_remote_name_request_complete_get_bd_addr(packet, addr);
            if (hci_event_remote_name_request_complete_get_status(packet) == ERROR_CODE_SUCCESS &&
                have_keyboard && bd_addr_cmp(addr, keyboard_addr) == 0) {
                set_keyboard_name(hci_event_remote_name_request_complete_get_remote_name(packet));
                printf("Keyboard name: %s\n", keyboard_name);
            }
            break;

        case HCI_EVENT_AUTHENTICATION_COMPLETE:
            printf("Authentication complete, status 0x%02x\n",
                   hci_event_authentication_complete_get_status(packet));
            break;

        case HCI_EVENT_DISCONNECTION_COMPLETE:
            pin_requested = false;
            printf("Baseband disconnect, reason 0x%02x\n",
                   hci_event_disconnection_complete_get_reason(packet));
            break;

        case HCI_EVENT_PIN_CODE_REQUEST:
            hci_event_pin_code_request_get_bd_addr(packet, addr);
            if (pairing) {
                printf("\n*** PIN requested by %s: type %s then press Enter ON THE KEYBOARD ***\n\n",
                       bd_addr_to_str(addr), PAIRING_PIN);
                pin_requested = true;
                gap_pin_code_response(addr, PAIRING_PIN);
            } else {
                printf("PIN requested by %s but not in pairing mode - rejecting\n", bd_addr_to_str(addr));
                gap_pin_code_negative(addr);
            }
            break;

        case HCI_EVENT_USER_PASSKEY_NOTIFICATION:
            printf("\n*** Type %06" PRIu32 " then press Enter ON THE KEYBOARD ***\n\n",
                   hci_event_user_passkey_notification_get_numeric_value(packet));
            break;

        case HCI_EVENT_USER_CONFIRMATION_REQUEST:
            // A keyboard while pairing one, or the device pairing with us as a keyboard (bt_out.c)
            hci_event_user_confirmation_request_get_bd_addr(packet, addr);
            if (pairing || bt_out_accepts_pairing(addr)) {
                gap_ssp_confirmation_response(addr);
            } else {
                printf("Pairing request from %s refused (not in pairing mode)\n", bd_addr_to_str(addr));
                gap_ssp_confirmation_negative(addr);
            }
            break;

        case HCI_EVENT_HID_META:
            hid_event(packet, size);
            break;

        default:
            break;
    }
}

// --- public ---------------------------------------------------------------------------------

void bt_keyboard_init(void) {
    l2cap_init();
    sdp_init();  // lets the keyboard query us (some keyboards do on reconnect)

    bt_demux_begin(BT_DEMUX_KEYBOARD);   // shares the HID channels with bt_out.c
    hid_host_init(hid_descriptor_storage, sizeof(hid_descriptor_storage));
    hid_host_register_packet_handler(packet_handler);

    gap_set_local_name("AKB Dongle");   // bt_out.c adds " (BT2)" etc. for the Bluetooth devices
    // Class of device: set by bt_out.c (a keyboard, for the device it pairs with)
    gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_SNIFF_MODE | LM_LINK_POLICY_ENABLE_ROLE_SWITCH);
    hci_set_master_slave_policy(HCI_ROLE_MASTER);
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_DISPLAY_ONLY);
    gap_set_bondable_mode(1);
    gap_connectable_control(1);   // paired keyboard can reconnect to us
    gap_discoverable_control(0);

    btstack_run_loop_set_timer_handler(&battery_timer, battery_timer_handler);

    hci_event_callback_registration.callback = &packet_handler;
    hci_add_event_handler(&hci_event_callback_registration);
}

void bt_keyboard_power_on(void) {
    hci_power_control(HCI_POWER_ON);
}

bool bt_keyboard_is_keyboard(const bd_addr_t addr) {
    return have_keyboard && bd_addr_cmp(addr, keyboard_addr) == 0;
}

bt_kb_status_t bt_keyboard_status(void) {
    if (pin_requested && state == ST_CONNECTING) return BT_KB_WAIT_PIN;
    switch (state) {
        case ST_OFF:        return BT_KB_OFF;
        case ST_INQUIRY:    return BT_KB_PAIRING;
        case ST_CONNECTING: return pairing ? BT_KB_PAIRING : BT_KB_CONNECTING;
        case ST_CONNECTED:  return BT_KB_CONNECTED;
        case ST_IDLE:
        default:            return pairing ? BT_KB_PAIRING : BT_KB_IDLE;
    }
}

void bt_keyboard_start_pairing(void) {
    if (state == ST_OFF) return;
    printf("Pairing mode: hold the keyboard's power button until its LED blinks.\n");
    pairing = true;
    pairing_deadline_ms = btstack_run_loop_get_time_ms() + PAIRING_TIMEOUT_MS;
    if (state == ST_CONNECTED) {
        hid_host_disconnect(hid_cid);  // CONNECTION_CLOSED -> next_action() -> inquiry
    } else if (state == ST_IDLE) {
        schedule(10);
    }
}

// Delete every stored pairing except the Bluetooth device's (bt_out.c).
static void delete_keyboard_link_keys(void) {
    bd_addr_t addrs[8];
    int n = 0;
    btstack_link_key_iterator_t it;
    bd_addr_t addr;
    link_key_t key;
    link_key_type_t type;
    if (gap_link_key_iterator_init(&it)) {
        while (gap_link_key_iterator_get_next(&it, addr, key, &type) && n < 8) {
            if (!bt_out_is_host(addr)) bd_addr_copy(addrs[n++], addr);
        }
        gap_link_key_iterator_done(&it);
    }
    for (int i = 0; i < n; i++) gap_drop_link_key_for_bd_addr(addrs[i]);
}

void bt_keyboard_unpair(void) {
    if (state == ST_OFF) return;
    printf("Unpairing: forgetting the keyboard.\n");
    delete_keyboard_link_keys();
    have_keyboard = false;
    reconnect_left = 0;
    battery_percent = -1;
    keyboard_name[0] = 0;
    // No keyboard paired -> look for one, like a new dongle (no time limit)
    pairing = true;
    printf("Pairing mode: hold the keyboard's power button until its LED blinks.\n");
    if (state == ST_CONNECTED || state == ST_CONNECTING) {
        hid_host_disconnect(hid_cid);  // CONNECTION_CLOSED -> next_action() -> inquiry
    } else if (state == ST_IDLE) {
        schedule(10);
    }                                  // ST_INQUIRY: already searching
}

void bt_keyboard_toggle_raw_log(void) {
    raw_log = !raw_log;
    printf("Raw report log %s\n", raw_log ? "on" : "off");
}

void bt_keyboard_print_status(void) {
    static const char *const names[] = {"off", "idle", "inquiry", "connecting", "connected"};
    printf("State: %s%s\n", names[state], pairing ? " (pairing)" : "");
    if (have_keyboard) printf("Paired keyboard: %s %s\n", bd_addr_to_str(keyboard_addr), keyboard_name);
    if (battery_percent >= 0) printf("Keyboard battery: %d%%\n", battery_percent);
}

bool bt_keyboard_address(char out[20]) {
    if (!have_keyboard) return false;
    strcpy(out, bd_addr_to_str(keyboard_addr));
    return true;
}

int bt_keyboard_battery(void) {
    return battery_percent;
}

const char *bt_keyboard_name(void) {
    return keyboard_name;
}

int bt_keyboard_connected_seconds(void) {
    if (state != ST_CONNECTED) return -1;
    return (int)((btstack_run_loop_get_time_ms() - connected_at_ms) / 1000);
}
