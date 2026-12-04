#ifndef HID_DEVICE_MULTI_H
#define HID_DEVICE_MULTI_H

// BTstack's HID device (src/classic/hid_device.h) with several host connections at the
// same time; see hid_device_multi.c. Same API, functions named hidm_* instead of
// hid_device_*. Events: HCI_EVENT_HID_META with the HID_SUBEVENT_* of hid_device.

#include <stdbool.h>
#include <stdint.h>
#include "btstack.h"

#define HIDM_MAX_CONNECTIONS 3

void hidm_init(bool boot_protocol_mode_supported, uint16_t descriptor_len, const uint8_t *descriptor);
void hidm_deinit(void);
void hidm_accept_truncated_hid_reports(bool accept_truncated);
void hidm_register_packet_handler(btstack_packet_handler_t callback);
void hidm_register_report_request_callback(int (*callback)(uint16_t hid_cid, hid_report_type_t report_type,
        uint16_t report_id, int *out_report_size, uint8_t *out_report));
void hidm_register_set_report_callback(void (*callback)(uint16_t hid_cid, hid_report_type_t report_type,
        int report_size, uint8_t *report));
void hidm_register_report_data_callback(void (*callback)(uint16_t cid, hid_report_type_t report_type,
        uint16_t report_id, int report_size, uint8_t *report));
void hidm_request_can_send_now_event(uint16_t hid_cid);
void hidm_send_interrupt_message(uint16_t hid_cid, const uint8_t *message, uint16_t message_len);
void hidm_send_control_message(uint16_t hid_cid, const uint8_t *message, uint16_t message_len);
// Fails with ERROR_CODE_COMMAND_DISALLOWED if this host is already (being) connected,
// BTSTACK_MEMORY_ALLOC_FAILED if all connections are in use.
uint8_t hidm_connect(bd_addr_t addr, uint16_t *hid_cid);
void hidm_disconnect_interrupt_channel(uint16_t hid_cid);
void hidm_disconnect_control_channel(uint16_t hid_cid);
void hidm_disconnect(uint16_t hid_cid);
int hidm_in_boot_protocol_mode(uint16_t hid_cid);

#endif
