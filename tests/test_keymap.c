// Host test for src/keymap.c: key translation and settings storage / migration.
// Run: tests/run.sh
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "tusb.h"
#include "btstack_tlv.h"
#include "keymap.h"
#include "output.h"

// --- stubs -------------------------------------------------------------------------
static uint8_t tlv_data[64];
static int tlv_len = -1;   // -1 = tag not stored

static int tlv_get(void *ctx, uint32_t tag, uint8_t *buf, uint32_t size) {
    (void)ctx; (void)tag;
    if (tlv_len < 0) return 0;
    int n = tlv_len < (int)size ? tlv_len : (int)size;
    memcpy(buf, tlv_data, n);
    return n;
}
static int tlv_store(void *ctx, uint32_t tag, const uint8_t *data, uint32_t len) {
    (void)ctx; (void)tag;
    memcpy(tlv_data, data, len);
    tlv_len = (int)len;
    return 0;
}
static void tlv_delete(void *ctx, uint32_t tag) { (void)ctx; (void)tag; tlv_len = -1; }
static const btstack_tlv_t tlv_impl = { .get_tag = tlv_get, .store_tag = tlv_store, .delete_tag = tlv_delete };
void btstack_tlv_get_instance(const btstack_tlv_t **tlv, void **ctx) { *tlv = &tlv_impl; *ctx = NULL; }

static uint8_t out_mods, out_keys[6];
static uint16_t got_consumer;
static int selected = -1;
void out_keyboard(uint8_t m, const uint8_t k[6]) { out_mods = m; memcpy(out_keys, k, 6); }
void out_consumer(uint16_t u) { got_consumer = u; }
bool out_select(int t) { selected = t; return true; }
static int paired_target = -1;
void out_pair(int t) { paired_target = t; }

// --- helpers -------------------------------------------------------------------------
#define LCTRL  KEYBOARD_MODIFIER_LEFTCTRL
#define LALT   KEYBOARD_MODIFIER_LEFTALT
#define LGUI   KEYBOARD_MODIFIER_LEFTGUI
#define RCTRL  KEYBOARD_MODIFIER_RIGHTCTRL
#define RALT   KEYBOARD_MODIFIER_RIGHTALT
#define RGUI   KEYBOARD_MODIFIER_RIGHTGUI
#define LSHIFT KEYBOARD_MODIFIER_LEFTSHIFT

// Press (physical modifiers, fn, one key), check the output, then release everything.
static void press(uint8_t mods, bool fn, uint8_t key, uint8_t want_mods, uint8_t want_key, uint16_t want_cons) {
    uint8_t keys[6] = {key};
    uint16_t cons = 0;
    if (key == 0xB8) { keys[0] = 0; cons = 0xB8; }   // Eject arrives as a consumer usage
    keymap_update(mods, keys, 6, fn, cons);
    if (out_mods != want_mods || out_keys[0] != want_key || got_consumer != want_cons) {
        fprintf(stderr, "FAIL: in mods=%02x fn=%d key=%02x -> mods=%02x key=%02x cons=%04x, want %02x %02x %04x\n",
               mods, fn, key, out_mods, out_keys[0], got_consumer, want_mods, want_key, want_cons);
        assert(0);
    }
    keymap_update(0, (uint8_t[6]){0}, 6, false, 0);
    assert(out_mods == 0 && out_keys[0] == 0 && got_consumer == 0);
}

static void set(const char *n, const char *v) {
    if (!keymap_set(n, v)) { fprintf(stderr, "FAIL: set %s %s\n", n, v); assert(0); }
}

int main(void) {
    // 1. Nothing stored: Mac defaults
    keymap_init();
    press(LGUI, false, HID_KEY_C, LGUI, HID_KEY_C, 0);
    press(LALT, false, 0, LALT, 0, 0);
    press(RGUI, false, 0, RGUI, 0, 0);
    press(RALT, false, 0, RALT, 0, 0);
    press(LCTRL | LSHIFT, false, HID_KEY_A, LCTRL | LSHIFT, HID_KEY_A, 0);
    press(0, true, HID_KEY_ARROW_LEFT, 0, HID_KEY_HOME, 0);
    press(0, true, 0, 0, 0, 0);                                     // Fn alone sends nothing
    press(0, false, HID_KEY_F8, 0, 0, HID_USAGE_CONSUMER_PLAY_PAUSE);
    press(0, true, HID_KEY_F8, 0, HID_KEY_F8, 0);
    press(0, false, 0xB8, 0, 0, 0xB8);                              // Eject

    // 2. Version-1 settings (both swaps on, F-keys first, Eject = Delete) are migrated
    tlv_len = 5;
    memcpy(tlv_data, (uint8_t[]){1, 1, 1, 1, 1}, 5);
    keymap_init();
    const keymap_config_t *c = keymap_config();
    assert(c->target[MOD_KEY_FN] == KEY_TARGET_CTRL && c->target[MOD_KEY_LEFT_CTRL] == KEY_TARGET_FN);
    assert(c->target[MOD_KEY_LEFT_OPTION] == KEY_TARGET_WIN && c->target[MOD_KEY_LEFT_CMD] == KEY_TARGET_ALT);
    assert(c->target[MOD_KEY_RIGHT_CMD] == KEY_TARGET_ALT && c->target[MOD_KEY_RIGHT_OPTION] == KEY_TARGET_WIN);
    assert(c->fkeys_first && c->eject_as_delete);
    assert(tlv_len == 9 && tlv_data[0] == 2);                       // re-saved in the new format
    press(0, true, HID_KEY_C, LCTRL, HID_KEY_C, 0);                 // physical Fn -> Ctrl
    press(LCTRL, false, HID_KEY_ARROW_LEFT, 0, HID_KEY_HOME, 0);    // physical Ctrl -> Fn
    press(LALT, false, 0, LGUI, 0, 0);
    press(LGUI, false, 0, LALT, 0, 0);
    press(RGUI, false, 0, RALT, 0, 0);
    press(RALT, false, 0, RGUI, 0, 0);
    press(0, false, HID_KEY_F8, 0, HID_KEY_F8, 0);
    press(LCTRL, false, HID_KEY_F8, 0, 0, HID_USAGE_CONSUMER_PLAY_PAUSE);
    press(0, false, 0xB8, 0, HID_KEY_DELETE, 0);

    // 3. Stored v2 settings load back unchanged
    keymap_init();
    assert(keymap_config()->target[MOD_KEY_FN] == KEY_TARGET_CTRL && keymap_config()->eject_as_delete);

    // 4. Right side set independently
    set("right_cmd", "ctrl");
    set("right_option", "win");
    press(RGUI, false, HID_KEY_C, RCTRL, HID_KEY_C, 0);
    press(RALT, false, 0, RGUI, 0, 0);
    press(LGUI, false, 0, LALT, 0, 0);                              // left side untouched
    set("RIGHT_CMD", "Fn");                                         // names/values case-insensitive
    press(RGUI, false, HID_KEY_ARROW_UP, 0, HID_KEY_PAGE_UP, 0);
    set("left_option", "ctrl");
    set("fn", "ctrl");
    press(LALT, true, 0, LCTRL, 0, 0);                              // two keys -> same modifier

    // 5. Bad input rejected, nothing changed
    assert(!keymap_set("right_cmd", "shift"));
    assert(!keymap_set("swap_fn_ctrl", "1"));
    assert(!keymap_set("top_row", "x"));
    assert(keymap_config()->target[MOD_KEY_RIGHT_CMD] == KEY_TARGET_FN);

    // 6. Fn+Esc toggles the top row and saves it
    bool before = keymap_config()->fkeys_first;
    press(RGUI, false, HID_KEY_ESCAPE, 0, 0, 0);                    // right Cmd is Fn now
    assert(keymap_config()->fkeys_first == !before);

    // 6b. Fn+1..Fn+4 pick where typing goes; the digit itself isn't typed
    press(RGUI, false, HID_KEY_2, 0, 0, 0);
    assert(selected == 2);
    press(RGUI, false, HID_KEY_4, 0, 0, 0);
    assert(selected == 4);
    press(RGUI, false, HID_KEY_3, 0, 0, 0);
    assert(selected == 3);
    press(RGUI, false, HID_KEY_1, 0, 0, 0);
    assert(selected == OUT_USB);
    press(RGUI, false, HID_KEY_5, 0, HID_KEY_5, 0);                  // Fn+5: just "5"
    assert(selected == OUT_USB);
    selected = -1;
    press(0, false, HID_KEY_2, 0, HID_KEY_2, 0);                     // without Fn: just "2"
    assert(selected == -1);

    // 6c. Holding Fn+2..Fn+4 for 3 s pairs for that number; Fn+1 doesn't; releasing earlier doesn't
    keymap_update(RGUI, (uint8_t[6]){HID_KEY_3}, 6, false, 0);
    assert(selected == 3);
    keymap_task(1000);                                               // starts timing
    keymap_task(3999);
    assert(paired_target == -1);
    keymap_update(0, (uint8_t[6]){HID_KEY_3}, 6, false, 0);          // Fn let go, 3 still held: counts
    keymap_task(4000);
    assert(paired_target == 3);
    paired_target = -1;
    keymap_task(9000);                                               // only once
    assert(paired_target == -1);
    keymap_update(0, (uint8_t[6]){0}, 6, false, 0);
    keymap_update(RGUI, (uint8_t[6]){HID_KEY_2}, 6, false, 0);       // released after 2.9 s
    keymap_task(10000);
    keymap_task(12900);
    keymap_update(RGUI, (uint8_t[6]){0}, 6, false, 0);
    keymap_task(20000);
    assert(paired_target == -1 && selected == 2);
    keymap_update(RGUI, (uint8_t[6]){HID_KEY_1}, 6, false, 0);       // Fn+1 held: nothing
    keymap_task(20000);
    keymap_task(30000);
    assert(paired_target == -1 && selected == OUT_USB);
    keymap_update(0, (uint8_t[6]){0}, 6, false, 0);

    // 7. Key press counter: presses count, releases and held keys don't
    uint32_t n0 = keymap_press_count();
    keymap_update(0, (uint8_t[6]){HID_KEY_A}, 6, false, 0);
    keymap_update(0, (uint8_t[6]){HID_KEY_A}, 6, false, 0);          // still held
    assert(keymap_press_count() == n0 + 1);
    keymap_update(LSHIFT, (uint8_t[6]){HID_KEY_A, HID_KEY_B}, 6, false, 0);
    assert(keymap_press_count() == n0 + 3);                          // shift + B
    keymap_update(0, (uint8_t[6]){0}, 6, false, 0);                  // release all
    assert(keymap_press_count() == n0 + 3);

    // 8. Reset
    keymap_reset_config();
    press(RGUI, false, 0, RGUI, 0, 0);
    press(0, true, HID_KEY_ARROW_LEFT, 0, HID_KEY_HOME, 0);
    keymap_print_config();

    // 9. Corrupt / unknown stored data is ignored
    tlv_len = 9;
    memcpy(tlv_data, (uint8_t[]){2, 9, 9, 9, 9, 9, 9, 0, 0}, 9);
    keymap_init();
    press(LGUI, false, 0, LGUI, 0, 0);
    tlv_len = 3;
    keymap_init();
    press(LALT, false, 0, LALT, 0, 0);

    printf("keymap tests passed\n");
    return 0;
}
