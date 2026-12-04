#ifndef KEYMAP_H
#define KEYMAP_H

#include <stdbool.h>
#include <stdint.h>

// Translates the Apple keyboard's state (including Fn and Eject) into keyboard reports,
// according to user settings stored in flash.
//
// Special keys can each be set to send something else (settings named after the key):
//   fn, left_ctrl, left_option, left_cmd, right_cmd, right_option  ->  ctrl | alt | win | fn
//   eject                                                         ->  eject | delete
// Left keys send left-hand modifiers, right keys right-hand ones.
//
// Top row ("top_row" setting):
//   media (default, like macOS): F1/F2 brightness, F7-F9 media, F10-F12 volume; Fn+Fx = Fx
//   fkeys:                       F1-F12 plain; Fn+Fx = media function
//   Fn+Esc toggles between the two.
// Always: Fn+Left/Right/Up/Down = Home/End/PageUp/PageDown, Fn+Backspace = Delete,
//         Fn+Enter = Insert, Fn+1 = type on the USB computer, Fn+2..Fn+4 = type on
//         Bluetooth device 2..4 (output.h).  ("Fn" = whichever key is set to send fn.)

typedef enum {
    KEY_TARGET_CTRL = 0,
    KEY_TARGET_ALT  = 1,
    KEY_TARGET_WIN  = 2,   // GUI / Cmd
    KEY_TARGET_FN   = 3,
} key_target_t;

typedef enum {
    MOD_KEY_FN,
    MOD_KEY_LEFT_CTRL,
    MOD_KEY_LEFT_OPTION,
    MOD_KEY_LEFT_CMD,
    MOD_KEY_RIGHT_CMD,
    MOD_KEY_RIGHT_OPTION,
    MOD_KEY_COUNT
} mod_key_t;

typedef struct {
    uint8_t target[MOD_KEY_COUNT];   // key_target_t for each physical special key
    bool fkeys_first;                // top row defaults to F1-F12
    bool eject_as_delete;            // Eject key sends Delete
} keymap_config_t;

// Load settings from flash (call after cyw43_arch_init, which sets up flash storage).
void keymap_init(void);

// Full current state of the physical keyboard. consumer = consumer-page usage (e.g. Eject).
void keymap_update(uint8_t modifiers, const uint8_t *keys, int num_keys, bool fn, uint16_t consumer);

// Release everything (e.g. on Bluetooth disconnect).
void keymap_release_all(void);

// Call from the main loop: Fn+2..Fn+4 held for 3 s starts pairing for that number.
void keymap_task(uint32_t now_ms);

// Number of physical key presses seen (any key, Fn and modifiers included; releases don't count).
uint32_t keymap_press_count(void);

const keymap_config_t *keymap_config(void);

// Change one setting by name (see above) and save it. Returns false on bad input.
bool keymap_set(const char *name, const char *value);
void keymap_reset_config(void);

// Prints "CFG name=value ..." (machine-readable, used by the config tools)
void keymap_print_config(void);

#endif
