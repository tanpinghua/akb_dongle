#ifndef BTSTACK_CONFIG_H
#define BTSTACK_CONFIG_H

// Bluetooth Classic HID host only (ENABLE_CLASSIC comes from pico_btstack_classic).

#define ENABLE_LOG_ERROR
#define ENABLE_PRINTF_HEXDUMP

// Requirements of the CYW43 HCI transport
#define HCI_OUTGOING_PRE_BUFFER_SIZE 4
#define HCI_ACL_CHUNK_SIZE_ALIGNMENT 4
#define HCI_ACL_PAYLOAD_SIZE (1021 + 4)

// Limit controller buffers / enable flow control to avoid overrunning the CYW43 shared bus
#define MAX_NR_CONTROLLER_ACL_BUFFERS 3
#define MAX_NR_CONTROLLER_SCO_PACKETS 3
#define ENABLE_HCI_CONTROLLER_TO_HOST_FLOW_CONTROL
#define HCI_HOST_ACL_PACKET_LEN 1024
#define HCI_HOST_ACL_PACKET_NUM 3
#define HCI_HOST_SCO_PACKET_LEN 120
#define HCI_HOST_SCO_PACKET_NUM 3

// Use malloc for BTstack's object pools (plenty of RAM on the RP2350)
#define HAVE_MALLOC

// Link keys are stored in flash (TLV) by the SDK's btstack_cyw43 glue
// Keyboard + 3 Bluetooth devices, plus room while pairing a replacement
#define NVM_NUM_LINK_KEYS 8
#define NVM_NUM_DEVICE_DB_ENTRIES 4

#define HAVE_EMBEDDED_TIME_MS
#define HAVE_ASSERT
#define HCI_RESET_RESEND_TIMEOUT_MS 1000

#endif
