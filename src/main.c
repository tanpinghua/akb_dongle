// Bluetooth (Classic) keyboard -> USB keyboard dongle for the Raspberry Pi Pico 2 W.
//
// Status LED:
//   fast blink   pairing mode (searching for a keyboard)
//   on + blip/s  keyboard wants the PIN: type 0000 + Enter on it now (within ~30 s)
//   on           keyboard connected (goes off for a moment on each key press)
//   slow blink   connecting to the paired keyboard
//   short blip   waiting for the paired keyboard (press a key on it to wake it)
//   triple blip  a settings tool (web page / dongle_config.py) has the console open
//   1-4 blinks  just switched typing to the USB computer (1) / Bluetooth device 2-4 (Fn+1..Fn+4)
// Pairing a Bluetooth device (console: host pair N) blinks fast like pairing a keyboard.
// Priority: button > pairing > switch > settings tool > keyboard status.
//
// BOOTSEL button (action happens on release; the LED shows what you'll get):
//   hold >= 8 s (LED fast blink)  unpair the keyboard; the dongle then looks for a new one
//
// No keyboard paired: the dongle searches for one (pairing mode, no time limit).
// Settings page: https://tanpinghua.github.io/akb_dongle/ (talks to the USB console).
//
// USB serial console (any baud except 1200): line commands, see console.h.
// Settings are changed with scripts/dongle_config.py (Windows + Linux).
// Opening the console at 1200 baud also reboots into the bootloader (used by flash.py).

#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "pico/bootrom.h"
#include "hardware/watchdog.h"
#include "hardware/sync.h"
#include "hardware/structs/ioqspi.h"
#include "hardware/structs/sio.h"
#include "bt_keyboard.h"
#include "bt_out.h"
#include "console.h"
#include "output.h"
#include "keymap.h"
#include "usb_hid.h"

#define HOLD_UNPAIR_MS 8000
#define KEY_BLINK_MS  60     // LED goes off this long on each key press while connected
#define SWITCH_SHOW_MS 1500  // LED shows the new target this long after Fn+1..Fn+4

// --- BOOTSEL button (shares the flash chip-select pin, so this must run from RAM) ---

static bool __no_inline_not_in_flash_func(bootsel_pressed)(void) {
    const uint CS_PIN_INDEX = 1;
    uint32_t flags = save_and_disable_interrupts();

    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl,
                    GPIO_OVERRIDE_LOW << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
    for (volatile int i = 0; i < 1000; ++i) {}

#if PICO_RP2040
    bool pressed = !(sio_hw->gpio_hi_in & (1u << CS_PIN_INDEX));
#else
    bool pressed = !(sio_hw->gpio_hi_in & SIO_GPIO_HI_IN_QSPI_CSN_BITS);
#endif

    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl,
                    GPIO_OVERRIDE_NORMAL << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
    restore_interrupts(flags);
    return pressed;
}

// How long the button has been held (0 = not held); updated by button_task().
static uint32_t held_ms;

static void button_task(void) {
    static absolute_time_t next_check;
    static uint32_t pressed_since;

    if (!time_reached(next_check)) return;
    next_check = make_timeout_time_ms(50);

    uint32_t now = to_ms_since_boot(get_absolute_time());
    if (bootsel_pressed()) {
        if (pressed_since == 0) pressed_since = now ? now : 1;
        held_ms = now - pressed_since;
        if (held_ms == 0) held_ms = 1;
    } else if (pressed_since) {
        // Released: act on how long it was held
        uint32_t held = now - pressed_since;
        pressed_since = 0;
        held_ms = 0;
        if (held >= HOLD_UNPAIR_MS) {
            bt_keyboard_unpair();   // forgets the keyboard and starts looking for a new one
        }
    }
}

// --- status LED ----------------------------------------------------------------------

static void led_task(void) {
    static bool led_on;
    static uint32_t seen_presses, blink_until;
    uint32_t t = to_ms_since_boot(get_absolute_time());
    bool want;

    // Pairing patterns win over the settings-tool pattern
    bt_kb_status_t st = bt_keyboard_status();
    bool pairing_now = st == BT_KB_PAIRING || st == BT_KB_WAIT_PIN || bt_out_pairing();
    uint32_t since_switch = out_ms_since_switch();

    uint32_t presses = keymap_press_count();
    if (presses != seen_presses) {
        seen_presses = presses;
        blink_until = t + KEY_BLINK_MS;
    }

    if (held_ms >= HOLD_UNPAIR_MS) {
        want = (t / 100) % 2;                       // release now -> unpair
    } else if (held_ms > 0) {
        want = false;                               // keep holding...
    } else if (bt_out_pairing() && st != BT_KB_PAIRING && st != BT_KB_WAIT_PIN) {
        want = (t / 150) % 2;                       // pairing a Bluetooth device
    } else if (!pairing_now && since_switch < SWITCH_SHOW_MS) {
        // just switched: after a short gap, as many blinks as the Fn number
        uint32_t blinks = (uint32_t)out_target();   // 1 = USB computer, 2..4 = Bluetooth device
        want = (since_switch / 150) % 2 == 1 && since_switch / 300 < blinks;
    } else if (!pairing_now && st == BT_KB_CONNECTED && out_waiting()) {
        want = (t / 500) % 2;                       // slow: trying to reach the Bluetooth device
    } else if (!pairing_now && usb_console_open()) {
        uint32_t p = t % 2000;                      // triple blip: settings tool connected
        want = p < 600 && (p % 200) < 80;
    } else {
        switch (bt_keyboard_status()) {
            case BT_KB_CONNECTED:  want = (int32_t)(t - blink_until) >= 0; break;  // off briefly per key press
            case BT_KB_PAIRING:    want = (t / 150) % 2;        break;
            case BT_KB_CONNECTING: want = (t / 500) % 2;        break;
            case BT_KB_WAIT_PIN:   want = (t % 1000) >= 100;    break;  // on, short off-blip each second
            case BT_KB_IDLE:       want = (t % 3000) < 60;      break;
            default:               want = false;                break;
        }
    }
    if (want != led_on) {
        led_on = want;
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, led_on);
    }
}

// ---------------------------------------------------------------------------------------

int main(void) {
    // Why did we (re)start? Checked before watchdog_enable() changes the markers.
    if (watchdog_enable_caused_reboot()) {
        console_set_reset_reason("watchdog-timeout");     // firmware hang
    } else if (watchdog_caused_reboot()) {
        console_set_reset_reason("software-reboot");      // watchdog_reboot()
    } else {
        console_set_reset_reason("power-on/reset");       // plugged in, RUN pin, or after flashing
    }

    stdio_init_all();  // UART on GP0/GP1

    if (cyw43_arch_init()) {
        printf("CYW43 init failed\n");
        // Still offer USB so the console / 1200-baud reset work
        usb_hid_init();
        while (true) usb_hid_task();
    }

    usb_hid_init();
    printf("\nAKB Dongle starting\n");

    keymap_init();       // reads Fn mode from flash (TLV is set up by cyw43_arch_init)
    bt_keyboard_init();  // the Apple keyboard side
    bt_out_init();       // the dongle as a Bluetooth keyboard for devices 2-4
    bt_keyboard_power_on();

    watchdog_enable(5000, true);

    while (true) {
        cyw43_arch_poll();   // runs BTstack
        usb_hid_task();      // runs TinyUSB
        button_task();
        out_task();
        keymap_task(to_ms_since_boot(get_absolute_time()));
        led_task();
        watchdog_update();
    }
}
