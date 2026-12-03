#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS OPT_OS_PICO
#endif

#define CFG_TUSB_RHPORT0_MODE   OPT_MODE_DEVICE
#define CFG_TUD_ENABLED         1
#define CFG_TUD_ENDPOINT0_SIZE  64

// Interfaces: HID keyboard, HID consumer control (media keys), CDC (console),
// and MSC (read-only drive with the config tools; only present in drive mode)
#define CFG_TUD_HID             2
#define CFG_TUD_CDC             1
#define CFG_TUD_MSC             1
#define CFG_TUD_MIDI            0
#define CFG_TUD_VENDOR          0

#define CFG_TUD_HID_EP_BUFSIZE  16

#define CFG_TUD_CDC_RX_BUFSIZE  256
#define CFG_TUD_CDC_TX_BUFSIZE  8192
#define CFG_TUD_CDC_EP_BUFSIZE  64

#define CFG_TUD_MSC_EP_BUFSIZE  512

#endif
