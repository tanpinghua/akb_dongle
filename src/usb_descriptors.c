// USB descriptors: boot keyboard + consumer control + CDC debug console.

#include <string.h>
#include "tusb.h"
#include "pico/unique_id.h"
#include "usb_hid.h"

// pid.codes test VID/PID (for private/non-distributed devices)
#define USB_VID 0x1209
#define USB_PID 0x0001

static const tusb_desc_device_t desc_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    // Interface Association Descriptor is required for CDC in a composite device
    .bDeviceClass       = TUSB_CLASS_MISC,
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = USB_VID,
    .idProduct          = USB_PID,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 1,
    .iProduct           = 2,
    .iSerialNumber      = 3,
    .bNumConfigurations = 1,
};

const uint8_t *tud_descriptor_device_cb(void) {
    return (const uint8_t *)&desc_device;
}

// --- HID report descriptors ------------------------------------------------

static const uint8_t desc_hid_keyboard[] = {
    TUD_HID_REPORT_DESC_KEYBOARD()          // no report ID: plain 8-byte boot report
};

static const uint8_t desc_hid_consumer[] = {
    TUD_HID_REPORT_DESC_CONSUMER()          // one 16-bit consumer usage
};

const uint8_t *tud_hid_descriptor_report_cb(uint8_t instance) {
    return instance == USB_HID_ITF_KEYBOARD ? desc_hid_keyboard : desc_hid_consumer;
}

// --- Configuration descriptor ----------------------------------------------

// Normal mode: keyboard + media keys + console.
// Drive mode: the same, plus a read-only USB drive (interface 4) with the config tools.
// The first four interfaces are identical in both, so the PC keeps the same keyboard/COM port.
enum {
    ITF_NUM_KEYBOARD,
    ITF_NUM_CONSUMER,
    ITF_NUM_CDC,
    ITF_NUM_CDC_DATA,
    ITF_NUM_MSC,
};
#define ITF_COUNT_NORMAL 4
#define ITF_COUNT_DRIVE  5

#define EPNUM_KEYBOARD   0x81
#define EPNUM_CONSUMER   0x82
#define EPNUM_CDC_NOTIF  0x83
#define EPNUM_CDC_OUT    0x04
#define EPNUM_CDC_IN     0x84
#define EPNUM_MSC_OUT    0x05
#define EPNUM_MSC_IN     0x85

#define CONFIG_LEN_NORMAL (TUD_CONFIG_DESC_LEN + 2 * TUD_HID_DESC_LEN + TUD_CDC_DESC_LEN)
#define CONFIG_LEN_DRIVE  (CONFIG_LEN_NORMAL + TUD_MSC_DESC_LEN)

#define COMMON_INTERFACES \
    TUD_HID_DESCRIPTOR(ITF_NUM_KEYBOARD, 4, HID_ITF_PROTOCOL_KEYBOARD, \
                       sizeof(desc_hid_keyboard), EPNUM_KEYBOARD, CFG_TUD_HID_EP_BUFSIZE, 1), \
    TUD_HID_DESCRIPTOR(ITF_NUM_CONSUMER, 5, HID_ITF_PROTOCOL_NONE, \
                       sizeof(desc_hid_consumer), EPNUM_CONSUMER, CFG_TUD_HID_EP_BUFSIZE, 5), \
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, 6, EPNUM_CDC_NOTIF, 8, EPNUM_CDC_OUT, EPNUM_CDC_IN, 64)

static const uint8_t desc_config_normal[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT_NORMAL, 0, CONFIG_LEN_NORMAL,
                          TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    COMMON_INTERFACES,
};

static const uint8_t desc_config_drive[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT_DRIVE, 0, CONFIG_LEN_DRIVE,
                          TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    COMMON_INTERFACES,
    TUD_MSC_DESCRIPTOR(ITF_NUM_MSC, 7, EPNUM_MSC_OUT, EPNUM_MSC_IN, 64),
};

const uint8_t *tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    return usb_descriptor_drive_mode() ? desc_config_drive : desc_config_normal;
}

// --- Strings ----------------------------------------------------------------

static const char *const string_desc[] = {
    NULL,                    // 0: language (handled below)
    "DIY",                   // 1: manufacturer
    "AKB Dongle",            // 2: product
    NULL,                    // 3: serial (board unique ID)
    "Keyboard",              // 4
    "Media Keys",            // 5
    "AKB Dongle Console",    // 6
    "AKB Dongle Files",      // 7
};

static uint16_t desc_str[33];

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void)langid;
    size_t count;

    if (index == 0) {
        desc_str[1] = 0x0409;  // English (US)
        count = 1;
    } else {
        char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
        const char *str;
        if (index == 3) {
            pico_get_unique_board_id_string(serial, sizeof(serial));
            str = serial;
        } else if (index < sizeof(string_desc) / sizeof(string_desc[0])) {
            str = string_desc[index];
        } else {
            return NULL;
        }
        count = strlen(str);
        if (count > 32) count = 32;
        for (size_t i = 0; i < count; i++) desc_str[1 + i] = (uint8_t)str[i];
    }

    desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * count + 2));
    return desc_str;
}
