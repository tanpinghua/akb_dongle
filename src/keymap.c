#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "tusb.h"
#include "btstack_tlv.h"
#include "keymap.h"
#include "output.h"

#define TLV_TAG_CONFIG  0x43464731u  // 'CFG1'
#define CONFIG_VERSION  2

#define CONSUMER_EJECT  0x00B8

// Internal pseudo key code for the Eject key (0xE8-0xFF is unused in the keyboard page)
#define KEY_EJECT       0xF0

#define MAX_HELD 8

#define PAIR_HOLD_MS 3000   // hold Fn+2..Fn+4 this long: pair a (new) device for that number

// Version 1 (two swap flags) - still read so existing settings carry over
typedef struct __attribute__((packed)) {
    uint8_t version;
    uint8_t swap_fn_ctrl;
    uint8_t swap_alt_cmd;
    uint8_t fkeys_first;
    uint8_t eject_as_delete;
} stored_config_v1_t;

typedef struct __attribute__((packed)) {
    uint8_t version;
    uint8_t target[MOD_KEY_COUNT];
    uint8_t fkeys_first;
    uint8_t eject_as_delete;
} stored_config_t;

// A physical key that is down, and what it was translated to when it was pressed.
// Keeping the translation means releasing Fn before the key does not leave a key stuck.
typedef struct {
    uint8_t  in;
    uint8_t  out_key;
    uint16_t out_consumer;
} held_key_t;

static held_key_t held[MAX_HELD];
static int num_held;
static keymap_config_t config;
static uint32_t press_count;        // physical key presses so far (for the activity blink)
// Fn+2..Fn+4 being held (to pair after PAIR_HOLD_MS)
static uint8_t  hold_key;           // physical key, 0 = none
static int      hold_target;
static bool     hold_timing;        // hold_start_ms is set (by keymap_task)
static uint32_t hold_start_ms;
static uint8_t prev_modifiers;

// Media function printed on the A1314's F-row (0 = none, stays a plain F-key)
static const uint16_t fkey_media[12] = {
    HID_USAGE_CONSUMER_BRIGHTNESS_DECREMENT,  // F1
    HID_USAGE_CONSUMER_BRIGHTNESS_INCREMENT,  // F2
    0,                                        // F3 (Exposé)
    0,                                        // F4 (Dashboard)
    0,                                        // F5
    0,                                        // F6
    HID_USAGE_CONSUMER_SCAN_PREVIOUS,         // F7
    HID_USAGE_CONSUMER_PLAY_PAUSE,            // F8
    HID_USAGE_CONSUMER_SCAN_NEXT,             // F9
    HID_USAGE_CONSUMER_MUTE,                  // F10
    HID_USAGE_CONSUMER_VOLUME_DECREMENT,      // F11
    HID_USAGE_CONSUMER_VOLUME_INCREMENT,      // F12
};

// Setting names of the special keys (index = mod_key_t) and their factory default
static const char *const mod_key_names[MOD_KEY_COUNT] = {
    "fn", "left_ctrl", "left_option", "left_cmd", "right_cmd", "right_option",
};
static const uint8_t mod_key_default[MOD_KEY_COUNT] = {
    KEY_TARGET_FN, KEY_TARGET_CTRL, KEY_TARGET_ALT, KEY_TARGET_WIN, KEY_TARGET_WIN, KEY_TARGET_ALT,
};
static const char *const target_names[] = {"ctrl", "alt", "win", "fn"};

// --- settings -------------------------------------------------------------------

static void default_config(keymap_config_t *c) {
    memset(c, 0, sizeof(*c));
    memcpy(c->target, mod_key_default, sizeof(c->target));
}

static void save_config(void) {
    const btstack_tlv_t *tlv;
    void *ctx;
    btstack_tlv_get_instance(&tlv, &ctx);
    if (tlv == NULL) return;
    stored_config_t s = {
        .version = CONFIG_VERSION,
        .fkeys_first = config.fkeys_first,
        .eject_as_delete = config.eject_as_delete,
    };
    memcpy(s.target, config.target, sizeof(s.target));
    tlv->store_tag(ctx, TLV_TAG_CONFIG, (const uint8_t *)&s, sizeof(s));
}

void keymap_init(void) {
    default_config(&config);
    const btstack_tlv_t *tlv;
    void *ctx;
    btstack_tlv_get_instance(&tlv, &ctx);
    if (tlv == NULL) return;

    uint8_t buf[32];
    int len = tlv->get_tag(ctx, TLV_TAG_CONFIG, buf, sizeof(buf));
    if (len == (int)sizeof(stored_config_t) && buf[0] == CONFIG_VERSION) {
        const stored_config_t *s = (const stored_config_t *)buf;
        for (int i = 0; i < MOD_KEY_COUNT; i++) {
            if (s->target[i] <= KEY_TARGET_FN) config.target[i] = s->target[i];
        }
        config.fkeys_first = s->fkeys_first;
        config.eject_as_delete = s->eject_as_delete;
    } else if (len == (int)sizeof(stored_config_v1_t) && buf[0] == 1) {
        const stored_config_v1_t *s = (const stored_config_v1_t *)buf;
        if (s->swap_fn_ctrl) {
            config.target[MOD_KEY_FN] = KEY_TARGET_CTRL;
            config.target[MOD_KEY_LEFT_CTRL] = KEY_TARGET_FN;
        }
        if (s->swap_alt_cmd) {
            config.target[MOD_KEY_LEFT_OPTION] = KEY_TARGET_WIN;
            config.target[MOD_KEY_LEFT_CMD] = KEY_TARGET_ALT;
            config.target[MOD_KEY_RIGHT_CMD] = KEY_TARGET_ALT;
            config.target[MOD_KEY_RIGHT_OPTION] = KEY_TARGET_WIN;
        }
        config.fkeys_first = s->fkeys_first;
        config.eject_as_delete = s->eject_as_delete;
        save_config();  // store in the new format
    }
}

const keymap_config_t *keymap_config(void) {
    return &config;
}

void keymap_print_config(void) {
    printf("CFG");
    for (int i = 0; i < MOD_KEY_COUNT; i++) {
        printf(" %s=%s", mod_key_names[i], target_names[config.target[i]]);
    }
    printf(" top_row=%s eject=%s\n",
           config.fkeys_first ? "fkeys" : "media",
           config.eject_as_delete ? "delete" : "eject");
}

bool keymap_set(const char *name, const char *value) {
    keymap_config_t c = config;
    bool found = false;

    for (int i = 0; i < MOD_KEY_COUNT && !found; i++) {
        if (strcasecmp(name, mod_key_names[i])) continue;
        found = true;
        int t = -1;
        for (int j = 0; j < (int)(sizeof(target_names) / sizeof(target_names[0])); j++) {
            if (!strcasecmp(value, target_names[j])) t = j;
        }
        if (t < 0) return false;
        c.target[i] = (uint8_t)t;
    }

    if (found) {
        // nothing more
    } else if (!strcasecmp(name, "top_row")) {
        if (!strcasecmp(value, "media")) c.fkeys_first = false;
        else if (!strcasecmp(value, "fkeys")) c.fkeys_first = true;
        else return false;
    } else if (!strcasecmp(name, "eject")) {
        if (!strcasecmp(value, "eject")) c.eject_as_delete = false;
        else if (!strcasecmp(value, "delete")) c.eject_as_delete = true;
        else return false;
    } else {
        return false;
    }
    config = c;
    save_config();
    return true;
}

void keymap_reset_config(void) {
    default_config(&config);
    save_config();
}

// --- translation ------------------------------------------------------------------

static void translate(uint8_t key, bool fn, held_key_t *h) {
    h->in = key;
    h->out_key = key;
    h->out_consumer = 0;

    if (key == KEY_EJECT) {
        if (config.eject_as_delete) {
            h->out_key = HID_KEY_DELETE;
        } else {
            h->out_key = 0;
            h->out_consumer = CONSUMER_EJECT;
        }
        return;
    }

    if (key >= HID_KEY_F1 && key <= HID_KEY_F12) {
        bool want_media = config.fkeys_first ? fn : !fn;
        uint16_t media = fkey_media[key - HID_KEY_F1];
        if (want_media && media) {
            h->out_key = 0;
            h->out_consumer = media;
        }
        return;
    }

    if (!fn) return;

    switch (key) {
        case HID_KEY_ESCAPE:
            config.fkeys_first = !config.fkeys_first;
            save_config();
            printf("Top row: %s\n", config.fkeys_first ? "fkeys" : "media");
            h->out_key = 0;  // swallow
            break;
        case HID_KEY_1:           // type on the USB computer
        case HID_KEY_2:           // ...or on Bluetooth device 2, 3, 4
        case HID_KEY_3:
        case HID_KEY_4:
            out_select(OUT_USB + (key - HID_KEY_1));
            if (key != HID_KEY_1) {   // held long enough, it pairs (see keymap_task)
                hold_key = key;
                hold_target = OUT_USB + (key - HID_KEY_1);
                hold_timing = false;
            }
            h->out_key = 0;
            break;
        case HID_KEY_BACKSPACE:   h->out_key = HID_KEY_DELETE;    break;
        case HID_KEY_ENTER:       h->out_key = HID_KEY_INSERT;    break;
        case HID_KEY_ARROW_UP:    h->out_key = HID_KEY_PAGE_UP;   break;
        case HID_KEY_ARROW_DOWN:  h->out_key = HID_KEY_PAGE_DOWN; break;
        case HID_KEY_ARROW_LEFT:  h->out_key = HID_KEY_HOME;      break;
        case HID_KEY_ARROW_RIGHT: h->out_key = HID_KEY_END;       break;
        default: break;
    }
}

// Output modifier bit for a target on the left / right side
static uint8_t target_bit(uint8_t target, bool right) {
    switch (target) {
        case KEY_TARGET_CTRL: return right ? KEYBOARD_MODIFIER_RIGHTCTRL : KEYBOARD_MODIFIER_LEFTCTRL;
        case KEY_TARGET_ALT:  return right ? KEYBOARD_MODIFIER_RIGHTALT  : KEYBOARD_MODIFIER_LEFTALT;
        case KEY_TARGET_WIN:  return right ? KEYBOARD_MODIFIER_RIGHTGUI  : KEYBOARD_MODIFIER_LEFTGUI;
        default:              return 0;   // KEY_TARGET_FN: no modifier bit
    }
}

void keymap_update(uint8_t modifiers, const uint8_t *keys, int num_keys, bool fn, uint16_t consumer) {
    // Which physical special keys are down
    bool down[MOD_KEY_COUNT] = {
        [MOD_KEY_FN]           = fn,
        [MOD_KEY_LEFT_CTRL]    = modifiers & KEYBOARD_MODIFIER_LEFTCTRL,
        [MOD_KEY_LEFT_OPTION]  = modifiers & KEYBOARD_MODIFIER_LEFTALT,
        [MOD_KEY_LEFT_CMD]     = modifiers & KEYBOARD_MODIFIER_LEFTGUI,
        [MOD_KEY_RIGHT_CMD]    = modifiers & KEYBOARD_MODIFIER_RIGHTGUI,
        [MOD_KEY_RIGHT_OPTION] = modifiers & KEYBOARD_MODIFIER_RIGHTALT,
    };
    static const bool right_side[MOD_KEY_COUNT] = {
        [MOD_KEY_RIGHT_CMD] = true, [MOD_KEY_RIGHT_OPTION] = true,
    };

    if (modifiers & (uint8_t)~prev_modifiers) press_count++;   // a modifier went down
    prev_modifiers = modifiers;

    // Shift keys (and a right Ctrl, which the A1314 doesn't have) pass through unchanged
    uint8_t out_mods = modifiers & (KEYBOARD_MODIFIER_LEFTSHIFT | KEYBOARD_MODIFIER_RIGHTSHIFT |
                                    KEYBOARD_MODIFIER_RIGHTCTRL);
    fn = false;
    for (int i = 0; i < MOD_KEY_COUNT; i++) {
        if (!down[i]) continue;
        if (config.target[i] == KEY_TARGET_FN) fn = true;
        else out_mods |= target_bit(config.target[i], right_side[i]);
    }
    modifiers = out_mods;

    // Physical keys that are down: normal keys plus Eject (as a pseudo key)
    uint8_t in_keys[7];
    int n_in = 0;
    for (int j = 0; j < num_keys && n_in < 6; j++) {
        if (keys[j] != HID_KEY_NONE) in_keys[n_in++] = keys[j];
    }
    if (consumer == CONSUMER_EJECT) {
        in_keys[n_in++] = KEY_EJECT;
        consumer = 0;
    }

    // Drop released keys (keep order of the rest)
    int n = 0;
    for (int i = 0; i < num_held; i++) {
        bool still_down = false;
        for (int j = 0; j < n_in; j++) {
            if (in_keys[j] == held[i].in) { still_down = true; break; }
        }
        if (still_down) held[n++] = held[i];
        else if (held[i].in == hold_key) hold_key = 0;   // released before the pairing hold
    }
    num_held = n;

    // Add newly pressed keys
    for (int j = 0; j < n_in; j++) {
        bool known = false;
        for (int i = 0; i < num_held; i++) {
            if (held[i].in == in_keys[j]) { known = true; break; }
        }
        if (known || num_held >= MAX_HELD) continue;
        translate(in_keys[j], fn, &held[num_held++]);
        press_count++;
    }

    // Build the reports
    uint8_t out_keys[6] = {0};
    int nk = 0;
    uint16_t cons = consumer;  // other consumer keys pass straight through
    for (int i = 0; i < num_held; i++) {
        if (held[i].out_key && nk < 6) out_keys[nk++] = held[i].out_key;
        if (held[i].out_consumer) cons = held[i].out_consumer;  // latest press wins
    }

    out_keyboard(modifiers, out_keys);
    out_consumer(cons);
}

uint32_t keymap_press_count(void) {
    return press_count;
}

void keymap_task(uint32_t now_ms) {
    if (!hold_key) return;
    if (!hold_timing) {
        hold_start_ms = now_ms;
        hold_timing = true;
    } else if (now_ms - hold_start_ms >= PAIR_HOLD_MS) {
        hold_key = 0;
        printf("Fn+%d held: pairing\n", hold_target);
        out_pair(hold_target);
    }
}

void keymap_release_all(void) {
    hold_key = 0;
    num_held = 0;
    prev_modifiers = 0;
    out_keyboard(0, (const uint8_t[6]){0});
    out_consumer(0);
}
