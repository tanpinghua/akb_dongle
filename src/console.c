#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "bt_keyboard.h"
#include "bt_out.h"
#include "console.h"
#include "keymap.h"
#include "output.h"
#include "usb_hid.h"

#define FW_VERSION "1.1"

static char line[80];
static int line_len;
static const char *reset_reason = "unknown";

void console_set_reset_reason(const char *reason) {
    reset_reason = reason;
}

static void print_help(void) {
    printf("Commands:\n"
           "  status                 keyboard / dongle status\n"
           "  get                    show settings\n"
           "  set KEY ctrl|alt|win|fn  what a special key sends; KEY is one of\n"
           "                         fn left_ctrl left_option left_cmd right_cmd right_option\n"
           "  set top_row media|fkeys  default function of F1-F12\n"
           "  set eject eject|delete   what the Eject key sends\n"
           "  reset                  settings back to defaults\n"
           "  pair                   pair a new keyboard (old one kept until a new one connects)\n"
           "  unpair                 forget the keyboard, then look for a new one\n"
           "  target 1|2|3|4         type on the USB computer (1) / Bluetooth device 2-4 (Fn+1..Fn+4);\n"
           "                         a number with no device yet goes into pairing mode for it;\n"
           "                         while pairing, any number stops it (the same one keeps its device)\n"
           "  host pair N            pair Bluetooth device N (2-4): a device that uses the dongle as its keyboard\n"
           "  host unpair N          forget Bluetooth device N\n"
           "  host connect N         connect to Bluetooth device N now\n"
           "  raw                    toggle raw report log\n"
           "  tap HEX                debug: press and release key usage HEX (e.g. 39 = Caps Lock)\n"
           "  boot                   reboot into the UF2 bootloader\n");
}

static void print_status(void) {
    static const char *const names[] = {"off", "idle", "pairing", "connecting", "wait_pin", "connected"};
    bt_kb_status_t st = bt_keyboard_status();
    char addr[20];
    bool have = bt_keyboard_address(addr);
    int battery = bt_keyboard_battery();
    uint32_t uptime = to_ms_since_boot(get_absolute_time()) / 1000;
    const char *name = bt_keyboard_name();


    bt_keyboard_print_status();
    bt_out_print_status();
    printf("Firmware %s, uptime %lus, last reset: %s\n", FW_VERSION, (unsigned long)uptime, reset_reason);
    printf("STA state=%s keyboard=%s battery=%d connected=%d caps=%d uptime=%lu reset=%s fw=%s target=%d\n",
           names[st], have ? addr : "none", battery, bt_keyboard_connected_seconds(),
           (out_leds() & 0x02) != 0, (unsigned long)uptime, reset_reason, FW_VERSION,
           out_target());
    if (name[0]) printf("KBN %s\n", name);   // keyboard name, may contain spaces
    for (int dev = BT_OUT_FIRST; dev <= BT_OUT_LAST; dev++) {   // Bluetooth devices
        char host[20];
        printf("BTD dev=%d host=%s state=%s connected=%d\n", dev, bt_out_address(dev, host) ? host : "none",
               bt_out_status_name(bt_out_status(dev)), bt_out_connected_seconds(dev));
        if (bt_out_name(dev)[0]) printf("BTN %d %s\n", dev, bt_out_name(dev));   // its name, may contain spaces
    }
    keymap_print_config();
}

static void execute(char *cmd) {
    char *argv[4] = {0};
    int argc = 0;
    for (char *tok = strtok(cmd, " \t"); tok && argc < 4; tok = strtok(NULL, " \t")) {
        argv[argc++] = tok;
    }
    if (argc == 0) return;
    const char *c = argv[0];

    // Our own log lines all start with "[uptime]". If the PC echoes them back (Linux
    // ttys echo until a program switches the port to raw mode), ignore them.
    if (c[0] == '[') return;

    if (!strcasecmp(c, "get")) {
        keymap_print_config();
    } else if (!strcasecmp(c, "set")) {
        if (argc != 3 || !keymap_set(argv[1], argv[2])) {
            printf("ERR usage: set <fn|left_ctrl|left_option|left_cmd|right_cmd|right_option> <ctrl|alt|win|fn>"
                   " | set top_row <media|fkeys> | set eject <eject|delete>\n");
            return;
        }
        printf("OK\n");
        keymap_print_config();
    } else if (!strcasecmp(c, "reset")) {
        keymap_reset_config();
        printf("OK\n");
        keymap_print_config();
    } else if (!strcasecmp(c, "status") || !strcasecmp(c, "s")) {
        print_status();
    } else if (!strcasecmp(c, "pair") || !strcasecmp(c, "p")) {
        bt_keyboard_start_pairing();
        printf("OK\n");
    } else if (!strcasecmp(c, "unpair") || !strcasecmp(c, "forget") || !strcasecmp(c, "f")) {
        bt_keyboard_unpair();
        printf("OK\n");
    } else if (!strcasecmp(c, "target") || !strcasecmp(c, "t")) {
        int t = argc == 2 ? (!strcasecmp(argv[1], "usb") ? OUT_USB : atoi(argv[1])) : 0;
        if (t < OUT_USB || t > OUT_LAST) {
            printf("ERR usage: target 1|2|3|4 (1 = USB computer, 2-4 = Bluetooth device)\n");
            return;
        }
        out_select(t);   // a number with no device yet: pairing mode for it
        printf("OK target=%d\n", out_target());
    } else if (!strcasecmp(c, "host")) {
        int dev = argc == 3 ? atoi(argv[2]) : 0;
        if (!bt_out_valid(dev)) {
            printf("ERR usage: host pair|unpair|connect N (N = 2, 3 or 4)\n");
            return;
        }
        if (!strcasecmp(argv[1], "pair")) {
            bt_out_start_pairing(dev);
        } else if (!strcasecmp(argv[1], "unpair")) {
            bt_out_unpair(dev);
        } else if (!strcasecmp(argv[1], "connect")) {
            bt_out_connect(dev, true);
        } else {
            printf("ERR usage: host pair|unpair|connect N (N = 2, 3 or 4)\n");
            return;
        }
        printf("OK\n");
    } else if (!strcasecmp(c, "tap") && argc == 2) {
        // Debug: a key press + release as if typed, through the key mapping and the
        // current target (USB or Bluetooth)
        unsigned long usage = strtoul(argv[1], NULL, 16);
        if (usage == 0 || usage > 0xE7) {
            printf("ERR usage: tap HEX (keyboard usage 01-E7)\n");
            return;
        }
        keymap_update(0, (const uint8_t[6]){(uint8_t)usage}, 6, false, 0);
        keymap_update(0, (const uint8_t[6]){0}, 6, false, 0);
        printf("OK\n");
    } else if (!strcasecmp(c, "raw") || !strcasecmp(c, "r")) {
        bt_keyboard_toggle_raw_log();
    } else if (!strcasecmp(c, "boot") || !strcasecmp(c, "b")) {
        printf("Rebooting into bootloader\n");
        sleep_ms(50);
        reset_usb_boot(0, 0);
    } else if (!strcasecmp(c, "help") || !strcasecmp(c, "h") || !strcmp(c, "?")) {
        print_help();
    } else {
        printf("ERR unknown command '%s' (try help)\n", c);
    }
}

// Called by usb_hid.c for every character received on the CDC port.
void usb_console_command_cb(char ch) {
    if (ch == '\r' || ch == '\n') {
        line[line_len] = 0;
        line_len = 0;
        execute(line);
    } else if (ch == 0x08 || ch == 0x7f) {
        if (line_len > 0) line_len--;
    } else if (line_len < (int)sizeof(line) - 1 && ch >= ' ') {
        line[line_len++] = ch;
    }
}
