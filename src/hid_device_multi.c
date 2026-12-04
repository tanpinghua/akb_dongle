/*
 * Modified copy of BTstack's src/classic/hid_device.c (see the copyright notice below):
 * several HID host connections at the same time instead of one. Changes:
 * - HIDM_MAX_CONNECTIONS connections (hidm_instances) instead of a single instance;
 * - functions renamed hid_device_* -> hidm_* (the SDK's hid_device.c is still built);
 * - HID_SUBEVENT_CONNECTION_CLOSED carries the connection's hid_cid (the original sends 0);
 * - a connection that fails or closes before it is set up is freed (and reported if outgoing);
 * - hid_create_sdp_record removed (use the SDK's).
 */
/*
 * Copyright (C) 2014 BlueKitchen GmbH
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. Neither the name of the copyright holders nor the names of
 *    contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 * 4. Any redistribution, use, or modification is done solely for
 *    personal benefit and not for any commercial purpose or for
 *    monetary gain.
 *
 * THIS SOFTWARE IS PROVIDED BY BLUEKITCHEN GMBH AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS
 * FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL BLUEKITCHEN
 * GMBH OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 * BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS
 * OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED
 * AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
 * THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 * Please inquire about commercial licensing options at 
 * contact@bluekitchen-gmbh.com
 *
 */

#define BTSTACK_FILE__ "hid_device_multi.c"

#include <string.h>

#include "bluetooth.h"
#include "bluetooth_psm.h"
#include "bluetooth_sdp.h"
#include "btstack_debug.h"
#include "btstack_event.h"
#include "btstack_hid_parser.h"
#include "classic/hid_device.h"
#include "hid_device_multi.h"
#include "classic/sdp_util.h"
#include "l2cap.h"

// prototypes
static int dummy_write_report(uint16_t hid_cid, hid_report_type_t report_type, uint16_t report_id, int * out_report_size, uint8_t * out_report);
static void dummy_set_report(uint16_t hid_cid, hid_report_type_t report_type, int report_size, uint8_t * report);
static void dummy_report_data(uint16_t hid_cid, hid_report_type_t report_type, uint16_t report_id, int report_size, uint8_t * report);

typedef enum {
    HID_DEVICE_IDLE,
    HID_DEVICE_CONNECTED,
    HID_DEVICE_W2_GET_REPORT,
    HID_DEVICE_W2_SET_REPORT,
    HID_DEVICE_W2_GET_PROTOCOL,
    HID_DEVICE_W2_SET_PROTOCOL,
    HID_DEVICE_W2_ANSWER_SET_PROTOCOL,
    HID_DEVICE_W2_SEND_UNSUPPORTED_REQUEST,
} hidm_state_t;

// hid device state
typedef struct hid_device {
    uint16_t  cid;
    bd_addr_t bd_addr;
    hci_con_handle_t con_handle;
    uint16_t  control_cid;
    uint16_t  interrupt_cid;
    uint8_t   incoming;
    uint8_t   connected;
    hidm_state_t state;
    hid_report_type_t report_type;
    uint8_t   report_id;
    uint16_t  expected_report_size;
    uint16_t  response_size;
    uint8_t   user_request_can_send_now;

    hid_handshake_param_type_t report_status;
    hid_protocol_mode_t protocol_mode;
} hidm_t;

// higher layer callbacks
static btstack_packet_handler_t hidm_callback;
static int  (*hci_device_get_report)   (uint16_t hid_cid, hid_report_type_t report_type, uint16_t report_id, int * out_report_size, uint8_t * out_report) = dummy_write_report;
static void (*hci_device_set_report)   (uint16_t hid_cid, hid_report_type_t report_type, int report_size, uint8_t * report) = dummy_set_report;
static void (*hci_device_report_data)  (uint16_t hid_cid, hid_report_type_t report_type, uint16_t report_id, int report_size, uint8_t * report) = dummy_report_data;

static hidm_t    hidm_instances[HIDM_MAX_CONNECTIONS];

static bool            hidm_boot_protocol_mode_supported;
static const uint8_t * hidm_descriptor;
static uint16_t        hidm_descriptor_len;
static bool            hidm_accept_shorter_hid_reports;


static uint16_t hidm_cid = 0;


static int dummy_write_report(uint16_t hid_cid, hid_report_type_t report_type, uint16_t report_id, int * out_report_size, uint8_t * out_report){
    UNUSED(hid_cid);
    UNUSED(report_type);
    UNUSED(report_id);
    UNUSED(out_report_size);
    UNUSED(out_report);
    return -1;
}

static void dummy_set_report(uint16_t hid_cid, hid_report_type_t report_type, int report_size, uint8_t * report){
    UNUSED(hid_cid);
    UNUSED(report_type);
    UNUSED(report_size);
    UNUSED(report);
}

static void dummy_report_data(uint16_t hid_cid, hid_report_type_t report_type, uint16_t report_id, int report_size, uint8_t * report){
    UNUSED(hid_cid);
    UNUSED(report_type);
    UNUSED(report_id);
    UNUSED(report_size);
    UNUSED(report);
}

static uint16_t hidm_get_next_cid(void){
    hidm_cid++;
    if (!hidm_cid){
        hidm_cid = 1;
    }
    return hidm_cid;
}

static hidm_t * hidm_get_instance_for_l2cap_cid(uint16_t cid){
    if (!cid) return NULL;
    for (int i = 0; i < HIDM_MAX_CONNECTIONS; i++){
        hidm_t * d = &hidm_instances[i];
        if (d->cid && ((d->control_cid == cid) || (d->interrupt_cid == cid))) return d;
    }
    return NULL;
}

static hidm_t * hidm_get_instance_for_hid_cid(uint16_t hid_cid){
    if (!hid_cid) return NULL;
    for (int i = 0; i < HIDM_MAX_CONNECTIONS; i++){
        if (hidm_instances[i].cid == hid_cid) return &hidm_instances[i];
    }
    return NULL;
}

static hidm_t * hidm_get_free_instance(void){
    for (int i = 0; i < HIDM_MAX_CONNECTIONS; i++){
        if (!hidm_instances[i].cid) return &hidm_instances[i];
    }
    return NULL;
}

static void hidm_free_instance(hidm_t * d){
    (void)memset(d, 0, sizeof(*d));
    d->con_handle = HCI_CON_HANDLE_INVALID;
}

static void hidm_setup_instance(hidm_t *hid_device, const uint8_t *bd_addr) {
    (void)memset(hid_device, 0, sizeof(*hid_device));
    (void)memcpy(hid_device->bd_addr, bd_addr, 6);
    hid_device->cid = hidm_get_next_cid();
    hid_device->protocol_mode = HID_PROTOCOL_MODE_REPORT;
    hid_device->con_handle    = HCI_CON_HANDLE_INVALID;
}

// The connection (being set up) with this host, or a new one
static hidm_t * hidm_provide_instance_for_bd_addr(bd_addr_t bd_addr){
    for (int i = 0; i < HIDM_MAX_CONNECTIONS; i++){
        hidm_t * d = &hidm_instances[i];
        if (d->cid && (memcmp(d->bd_addr, bd_addr, 6) == 0)) return d;
    }
    hidm_t * d = hidm_get_free_instance();
    if (d) hidm_setup_instance(d, bd_addr);
    return d;
}

static hidm_t * hidm_provide_existing(const uint8_t * bd_addr){
    for (int i = 0; i < HIDM_MAX_CONNECTIONS; i++){
        hidm_t * d = &hidm_instances[i];
        if (d->cid && (memcmp(d->bd_addr, bd_addr, 6) == 0)) return d;
    }
    return NULL;
}

static hidm_t * hidm_create_instance(void){
    return hidm_get_free_instance();
}

static inline void hidm_emit_connected_event(hidm_t * context, uint8_t status){
    uint8_t event[15];
    int pos = 0;
    event[pos++] = HCI_EVENT_HID_META;
    pos++;  // skip len
    event[pos++] = HID_SUBEVENT_CONNECTION_OPENED;
    little_endian_store_16(event,pos,context->cid);
    pos+=2;
    event[pos++] = status;
    reverse_bd_addr(context->bd_addr, &event[pos]);
    pos += 6;
    little_endian_store_16(event,pos,context->con_handle);
    pos += 2;
    event[pos++] = context->incoming;
    event[1] = pos - 2;
    hidm_callback(HCI_EVENT_PACKET, context->cid, &event[0], pos);
}   

static inline void hidm_emit_event(hidm_t * context, uint8_t subevent_type){
    uint8_t event[5];
    int pos = 0;
    event[pos++] = HCI_EVENT_HID_META;
    pos++;  // skip len
    event[pos++] = subevent_type;
    little_endian_store_16(event,pos,context->cid);
    pos+=2;
    event[1] = pos - 2;
    hidm_callback(HCI_EVENT_PACKET, context->cid, &event[0], pos);
}

static void hidm_trigger_user_request_if_pending(const hidm_t *hid_device) {// request user can send now if pending
    if (hid_device->user_request_can_send_now){
        l2cap_request_can_send_now_event((hid_device->control_cid));
    }
}

static void hidm_send_prepared_control_message(hidm_t * hid_device, uint16_t message_len){
    l2cap_send_prepared(hid_device->control_cid, message_len);
    hidm_trigger_user_request_if_pending(hid_device);
}

static int hid_report_size_valid(uint16_t cid, int report_id, hid_report_type_t report_type, int report_size){
    if (!report_size) return 0;
    if (hidm_in_boot_protocol_mode(cid)){
        switch (report_id){
            case HID_BOOT_MODE_KEYBOARD_ID:
                if (report_size < 8) return 0;
                break;
            case HID_BOOT_MODE_MOUSE_ID:
                if (report_size < 1) return 0;
                break;
            default:
                return 0;
        }
    } else {
        int size =  btstack_hid_get_report_size_for_id(report_id, report_type, hidm_descriptor, hidm_descriptor_len);
        if (size == 0) return 0;
        if (hidm_accept_shorter_hid_reports){
            if (report_size > size) return 0;
        } else {
            if (size != report_size) return 0;
        }
    }
    return 1;
}

static int hid_get_report_size_for_id(uint16_t cid, int report_id, hid_report_type_t report_type, uint16_t descriptor_len, const uint8_t * descriptor){
    if (hidm_in_boot_protocol_mode(cid)){
        switch (report_id){
            case HID_BOOT_MODE_KEYBOARD_ID:
                return 8;
            case HID_BOOT_MODE_MOUSE_ID:
                return 3;
            default:
                return 0;
        }
    } else {
        return btstack_hid_get_report_size_for_id(report_id, report_type, descriptor, descriptor_len);
    }
}

static hid_report_id_status_t hid_report_id_status(uint16_t cid, uint16_t report_id){
    if (hidm_in_boot_protocol_mode(cid)){
        switch (report_id){
            case HID_BOOT_MODE_KEYBOARD_ID:
            case HID_BOOT_MODE_MOUSE_ID:
                return HID_REPORT_ID_VALID;
            default:
                return HID_REPORT_ID_INVALID;
        }
    } else {
        return btstack_hid_report_id_valid(report_id, hidm_descriptor, hidm_descriptor_len);
    }
}

static hid_handshake_param_type_t hidm_set_report_cmd_is_valid(uint16_t cid, hid_report_type_t report_type, int report_size, uint8_t * report){
    int pos = 0;
    int report_id = 0;

    if (report_size == 0) {
        return HID_HANDSHAKE_PARAM_TYPE_ERR_INVALID_PARAMETER;
    }

    if (btstack_hid_report_id_declared(hidm_descriptor, hidm_descriptor_len)){
        report_id = report[pos++];
        hid_report_id_status_t report_id_status = hid_report_id_status(cid, report_id);
        switch (report_id_status){
            case HID_REPORT_ID_INVALID:
                return HID_HANDSHAKE_PARAM_TYPE_ERR_INVALID_REPORT_ID;
            default:
                break;
        }
    }
    
    if (!hid_report_size_valid(cid, report_id, report_type, report_size-pos)){
        // TODO clarify DCT/BI-03c
        return HID_HANDSHAKE_PARAM_TYPE_ERR_INVALID_PARAMETER;
    }
    return HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL;
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t * packet, uint16_t packet_size){
    UNUSED(channel);
    UNUSED(packet_size);
    int connected_before;
    uint16_t psm;
    uint8_t status;
    hidm_t * device = NULL;
    uint8_t param;
    bd_addr_t address;
    uint16_t local_cid;
    uint16_t pos;
    int report_size;
    uint8_t * outgoing_buffer;
    hid_message_type_t message_type;
    bool need_report_id;
    bool need_size;
    uint16_t response_size;

    switch (packet_type){
        case L2CAP_DATA_PACKET:
            device = hidm_get_instance_for_l2cap_cid(channel);
            if (!device) {
                log_error("no device with cid 0x%02x", channel);
                break;
            }
            if (packet_size < 1) break;

            message_type = (hid_message_type_t)(packet[0] >> 4);
            switch (message_type){
                case HID_MESSAGE_TYPE_GET_REPORT:
                    pos = 0;
                    device->report_type = (hid_report_type_t)(packet[pos++] & 0x03);
                    device->report_id = 0;
                    device->report_status = HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL;
                    device->state = HID_DEVICE_W2_GET_REPORT;

                    // get and validate report id if needed
                    need_report_id = false;
                    switch (device->protocol_mode){
                        case HID_PROTOCOL_MODE_BOOT:
                            need_report_id = true;
                            break;
                        case HID_PROTOCOL_MODE_REPORT:
                            need_report_id = btstack_hid_report_id_declared(hidm_descriptor, hidm_descriptor_len) != 0;
                            break;
                        default:
                            btstack_assert(false);
                            break;
                    }
                    if (need_report_id){
                        if (packet_size >= (pos + 1)){
                            device->report_id = packet[pos++];
                            if (hid_report_id_status(device->cid, device->report_id) == HID_REPORT_ID_INVALID){
                                device->report_status = HID_HANDSHAKE_PARAM_TYPE_ERR_INVALID_REPORT_ID;
                            }
                        } else {
                            device->report_status = HID_HANDSHAKE_PARAM_TYPE_ERR_INVALID_REPORT_ID;
                        }
                    }
                    if (device->report_status != HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL){
                        l2cap_request_can_send_now_event(device->control_cid);
                        break;
                    }

                    // calculate response size
                    device->expected_report_size = hid_get_report_size_for_id(device->cid, device->report_id, device->report_type, hidm_descriptor_len, hidm_descriptor);
                    response_size = device->expected_report_size + pos; // DATA [+ ReportID]

                    // if size bit is set in header, next two bytes indicate host buffer size
                    need_size = (packet[0] & 0x08) != 0;
                    if (need_size){
                        if (packet_size >= (pos + 2)) {
                            uint16_t host_buffer_size = little_endian_read_16(packet, pos);
                            // host buffer size does not include the DATA header
                            response_size = btstack_min(response_size, host_buffer_size + 1);
                        } else {
                            device->report_status = HID_HANDSHAKE_PARAM_TYPE_ERR_INVALID_PARAMETER;
                            l2cap_request_can_send_now_event(device->control_cid);
                            break;
                        }
                    }
                    device->response_size = response_size;

                    l2cap_request_can_send_now_event(device->control_cid);
                    break;

                case HID_MESSAGE_TYPE_SET_REPORT:
                    device->state = HID_DEVICE_W2_SET_REPORT;  
                    device->report_type = (hid_report_type_t)(packet[0] & 0x03);
                    if (packet_size < 1){
                        device->report_status = HID_HANDSHAKE_PARAM_TYPE_ERR_INVALID_PARAMETER;
                        break;
                    }

                    switch (device->protocol_mode){
                        case HID_PROTOCOL_MODE_BOOT: 
                            if (packet_size < 3){
                                device->report_status = HID_HANDSHAKE_PARAM_TYPE_ERR_INVALID_PARAMETER;
                                break;
                            }
                            device->report_id = packet[1];
                            device->report_status = hidm_set_report_cmd_is_valid(device->cid, device->report_type, packet_size - 1, &packet[1]);
                            if (device->report_status != HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL) break;
                            (*hci_device_set_report)(device->cid, device->report_type, packet_size-1, &packet[1]);
                            break;
                        case HID_PROTOCOL_MODE_REPORT:
                            device->report_status = hidm_set_report_cmd_is_valid(device->cid, device->report_type, packet_size - 1, &packet[1]);
                            if (device->report_status != HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL) break;
                            
                            if (packet_size >= 2){
                                (*hci_device_set_report)(device->cid, device->report_type, packet_size-1, &packet[1]);
                            } else {
                                uint8_t payload[] = {0};
                                (*hci_device_set_report)(device->cid, device->report_type, 1, payload);
                            } 
                            break;
                        default:
                            btstack_assert(false);
                            break;
                    }
                    device->report_type = (hid_report_type_t)(packet[0] & 0x03);
                    l2cap_request_can_send_now_event(device->control_cid);
                    break;
                case HID_MESSAGE_TYPE_GET_PROTOCOL:
                    device->state = HID_DEVICE_W2_GET_PROTOCOL;  
                    if (packet_size != 1) {
                        device->report_status = HID_HANDSHAKE_PARAM_TYPE_ERR_INVALID_PARAMETER;
                        break;
                    }
                    device->report_status = HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL;
                    // hidm_request_can_send_now_event(channel);
                    l2cap_request_can_send_now_event(device->control_cid);
                    break;

                case HID_MESSAGE_TYPE_SET_PROTOCOL:
                    device->state = HID_DEVICE_W2_SET_PROTOCOL;  
                    if (packet_size != 1) {
                        device->report_status = HID_HANDSHAKE_PARAM_TYPE_ERR_INVALID_PARAMETER;
                        break;
                    }
                    param = packet[0] & 0x01;
                    if (((hid_protocol_mode_t)param == HID_PROTOCOL_MODE_BOOT) && !hidm_boot_protocol_mode_supported){
                        device->report_status = HID_HANDSHAKE_PARAM_TYPE_ERR_INVALID_PARAMETER;
                        break;
                    }
                    device->protocol_mode = (hid_protocol_mode_t) param;
                    switch (device->protocol_mode){
                        case HID_PROTOCOL_MODE_BOOT: 
                            break;
                        case HID_PROTOCOL_MODE_REPORT:
                            break;
                        default:
                            btstack_assert(false);
                            break;
                    }
                    device->report_status = HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL;
                    l2cap_request_can_send_now_event(device->control_cid);
                    break;

                case HID_MESSAGE_TYPE_HID_CONTROL:
                    param = packet[0] & 0x0F;

                    switch ((hid_control_param_t)param){
                        case HID_CONTROL_PARAM_SUSPEND:
                            hidm_emit_event(device, HID_SUBEVENT_SUSPEND);
                            break;
                        case HID_CONTROL_PARAM_EXIT_SUSPEND:
                            hidm_emit_event(device, HID_SUBEVENT_EXIT_SUSPEND);
                            break;
                        case HID_CONTROL_PARAM_VIRTUAL_CABLE_UNPLUG:
                            hidm_emit_event(device, HID_SUBEVENT_VIRTUAL_CABLE_UNPLUG);
                            break;
                        default:
                            device->state = HID_DEVICE_W2_SEND_UNSUPPORTED_REQUEST;
                            l2cap_request_can_send_now_event(device->control_cid);
                            break;
                    }
                    break;

                case HID_MESSAGE_TYPE_DATA:
                    if (packet_size < 2) {
                        break;
                    }
                    pos = 0;
                    device->report_type = (hid_report_type_t)(packet[pos++] & 0x03);
                    device->report_id = 0;
                    if (btstack_hid_report_id_declared(hidm_descriptor, hidm_descriptor_len)){
                        device->report_id = packet[pos++];
                    }
                    
                    if (hid_report_id_status(device->cid, device->report_id) == HID_REPORT_ID_INVALID){
                        log_info("Ignore invalid report data packet");
                        break;
                    }
                    if (!hid_report_size_valid(device->cid, device->report_id, device->report_type, packet_size - pos)){
                        log_info("Ignore invalid report data packet, invalid size");
                        break;
                    }
                    (*hci_device_report_data)(device->cid, device->report_type, device->report_id, packet_size - pos, &packet[pos]);
                    break;
                default:
                    device->state = HID_DEVICE_W2_SEND_UNSUPPORTED_REQUEST;
                    l2cap_request_can_send_now_event(device->control_cid);
                    break;
            }
            break;
        case HCI_EVENT_PACKET:
            switch (packet[0]){
                case L2CAP_EVENT_INCOMING_CONNECTION:
                    switch (l2cap_event_incoming_connection_get_psm(packet)){
                        case PSM_HID_CONTROL:
                        case PSM_HID_INTERRUPT:
                            l2cap_event_incoming_connection_get_address(packet, address); 
                            device = hidm_provide_instance_for_bd_addr(address);
                            if (!device) {
                                log_error("L2CAP_EVENT_INCOMING_CONNECTION, cannot create instance for %s", bd_addr_to_str(address));
                                l2cap_decline_connection(channel);
                                break;
                            }
                            if ((device->con_handle == HCI_CON_HANDLE_INVALID) || (l2cap_event_incoming_connection_get_handle(packet) == device->con_handle)){
                                device->con_handle = l2cap_event_incoming_connection_get_handle(packet);
                                device->incoming = 1;
                                l2cap_event_incoming_connection_get_address(packet, device->bd_addr);
                                psm = l2cap_event_incoming_connection_get_psm(packet);
                                switch (psm){
                                    case PSM_HID_CONTROL:
                                        device->control_cid = l2cap_event_incoming_connection_get_local_cid(packet);
                                        break;
                                    case PSM_HID_INTERRUPT:
                                        device->interrupt_cid = l2cap_event_incoming_connection_get_local_cid(packet);
                                    break;
                                    default:
                                        break;
                                }

                                l2cap_accept_connection(channel);
                            } else {
                                l2cap_decline_connection(channel);
                                log_info("L2CAP_EVENT_INCOMING_CONNECTION, decline connection for %s", bd_addr_to_str(address));
                            }
                            break;
                        default:
                            l2cap_decline_connection(channel);
                            break;
                    }
                    break;
                case L2CAP_EVENT_CHANNEL_OPENED:
                    device = hidm_get_instance_for_l2cap_cid(l2cap_event_channel_opened_get_local_cid(packet));
                    if (!device) {
                        log_error("L2CAP_EVENT_CHANNEL_OPENED, no hid device for local cid 0x%02x", l2cap_event_channel_opened_get_local_cid(packet));
                        return;
                    }
                    status = l2cap_event_channel_opened_get_status(packet);
                    if (status) {
                        local_cid = l2cap_event_channel_opened_get_local_cid(packet);
                        if (device->control_cid == local_cid) device->control_cid = 0;
                        if (device->interrupt_cid == local_cid) device->interrupt_cid = 0;
                        if (device->incoming == 0){
                            // report error for outgoing connection
                            hidm_emit_connected_event(device, status);
                        }
                        // close what is left (its "closed" event frees the connection), or free it now
                        if (device->control_cid) {
                            l2cap_disconnect(device->control_cid);
                        } else if (device->interrupt_cid) {
                            l2cap_disconnect(device->interrupt_cid);
                        } else {
                            hidm_free_instance(device);
                        }
                        return;
                    }

                    // store con_handle
                    if (device->con_handle == HCI_CON_HANDLE_INVALID){
                        device->con_handle  = l2cap_event_channel_opened_get_handle(packet);
                    }

                    // store l2cap cid
                    psm = l2cap_event_channel_opened_get_psm(packet);
                    switch (psm){
                        case PSM_HID_CONTROL:
                            device->control_cid = l2cap_event_channel_opened_get_local_cid(packet);
                            break;
                        case PSM_HID_INTERRUPT:
                            device->interrupt_cid = l2cap_event_channel_opened_get_local_cid(packet);
                            break;
                        default:
                            break;
                    }

                    // connect HID Interrupt for outgoing
                    if ((device->incoming == 0) && (psm == PSM_HID_CONTROL)){
                        status = l2cap_create_channel(packet_handler, device->bd_addr, PSM_HID_INTERRUPT, l2cap_max_mtu(), &device->interrupt_cid);
                        break;
                    }

                    // emit connected if both channels are open
                    connected_before = device->connected;
                    if (!connected_before && device->control_cid && device->interrupt_cid){
                        device->connected = 1;
                        hidm_emit_connected_event(device, 0);
                    }
                    break;
                case L2CAP_EVENT_CHANNEL_CLOSED:
                    device = hidm_get_instance_for_l2cap_cid(l2cap_event_channel_closed_get_local_cid(packet));
                    if (!device) return;

                    if (l2cap_event_channel_closed_get_local_cid(packet) == device->interrupt_cid){
                        device->interrupt_cid = 0;
                    }
                    if (l2cap_event_channel_closed_get_local_cid(packet) == device->control_cid){
                        device->control_cid = 0;
                    }
                    if (!device->interrupt_cid && !device->control_cid){
                        if (device->connected) {
                            hidm_emit_event(device, HID_SUBEVENT_CONNECTION_CLOSED);
                        } else if (device->incoming == 0) {
                            hidm_emit_connected_event(device, L2CAP_CONNECTION_RESPONSE_RESULT_REFUSED_RESOURCES);
                        }
                        hidm_free_instance(device);
                    }
                    break;

                case L2CAP_EVENT_CAN_SEND_NOW:
                    local_cid = l2cap_event_can_send_now_get_local_cid(packet);
                    device = hidm_get_instance_for_l2cap_cid(local_cid);
                    if (!device) return;

                    l2cap_reserve_packet_buffer();
                    outgoing_buffer = l2cap_get_outgoing_buffer();

                    switch (device->state){
                        case HID_DEVICE_W2_GET_REPORT:{
                            if (device->report_status != HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL) {
                                outgoing_buffer[0] = (HID_MESSAGE_TYPE_HANDSHAKE << 4) | device->report_status;
                                hidm_send_prepared_control_message(device, 1);
                                break;
                            }

                            pos = 0;
                            outgoing_buffer[pos++] = (HID_MESSAGE_TYPE_DATA << 4) | device->report_type;
                            if (device->report_id != 0){
                                outgoing_buffer[pos++] = device->report_id;
                            }
                            
                            report_size = 0;
                            status = (*hci_device_get_report)(device->cid, device->report_type, device->report_id, &report_size, &outgoing_buffer[pos]);

                            switch (status){
                                case 0:
                                    device->report_status = HID_HANDSHAKE_PARAM_TYPE_NOT_READY;
                                    break;
                                case 1:
                                    if (report_size == 0){
                                        device->report_status = HID_HANDSHAKE_PARAM_TYPE_ERR_UNSUPPORTED_REQUEST;
                                        break;
                                    }
                                    if (device->expected_report_size != report_size){
                                        log_error("Expected report size of %d bytes, received %d", device->expected_report_size, report_size);
                                        device->report_status = HID_HANDSHAKE_PARAM_TYPE_ERR_UNSUPPORTED_REQUEST;
                                        break;
                                    }
                                    break;
                                default:
                                    device->report_status = HID_HANDSHAKE_PARAM_TYPE_ERR_UNSUPPORTED_REQUEST;
                                    break;
                            }
                            if (device->report_status != HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL){
                                outgoing_buffer[0] = (HID_MESSAGE_TYPE_HANDSHAKE << 4) | device->report_status;
                                hidm_send_prepared_control_message(device, 1);
                            } else {
                                hidm_send_prepared_control_message(device, device->response_size);
                            }
                            break;
                        }
                        case HID_DEVICE_W2_SET_REPORT:
                        case HID_DEVICE_W2_SET_PROTOCOL:
                            outgoing_buffer[0] = (HID_MESSAGE_TYPE_HANDSHAKE << 4) | device->report_status;
                            hidm_send_prepared_control_message(device, 1);
                            break;
                        case HID_DEVICE_W2_GET_PROTOCOL:
                            if (device->report_status != HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL){
                                outgoing_buffer[0] = (HID_MESSAGE_TYPE_HANDSHAKE << 4) | device->report_status;
                                hidm_send_prepared_control_message(device, 1);
                            } else {
                                outgoing_buffer[0] = (HID_MESSAGE_TYPE_DATA << 4);
                                outgoing_buffer[1] =  device->protocol_mode;
                                hidm_send_prepared_control_message(device, 2);
                            }
                            break;
                        case HID_DEVICE_W2_SEND_UNSUPPORTED_REQUEST:
                            outgoing_buffer[0] = (HID_MESSAGE_TYPE_HANDSHAKE << 4) | HID_HANDSHAKE_PARAM_TYPE_ERR_UNSUPPORTED_REQUEST;
                            hidm_send_prepared_control_message(device, 1);
                            break;
                        default:
                            l2cap_release_packet_buffer();
                            if (device->user_request_can_send_now){
                                device->user_request_can_send_now = 0;
                                hidm_emit_event(device, HID_SUBEVENT_CAN_SEND_NOW);
                            }
                            break;
                    }
                    device->state = HID_DEVICE_IDLE;
                    break;
                default:
                    break;
            }
            break;
        default:
            break;
    }
}

/**
 * @brief Set up HID Device 
 */
void hidm_init(bool boot_protocol_mode_supported, uint16_t descriptor_len, const uint8_t * descriptor){
    hidm_boot_protocol_mode_supported = boot_protocol_mode_supported;
    hidm_descriptor =  descriptor;
    hidm_descriptor_len = descriptor_len;
    hidm_accept_shorter_hid_reports = false;
    hci_device_get_report = dummy_write_report;
    hci_device_set_report = dummy_set_report;
    hci_device_report_data = dummy_report_data;

    l2cap_register_service(packet_handler, PSM_HID_INTERRUPT, 100, gap_get_security_level());
    l2cap_register_service(packet_handler, PSM_HID_CONTROL,   100, gap_get_security_level());
}

void hidm_deinit(void){
    // Test-only: the deinit functions of all protocols/profiles have to be called before a new init

    hidm_callback = NULL;
    hci_device_get_report = NULL;
    hci_device_set_report = NULL;
    hci_device_report_data = NULL;

    for (int i = 0; i < HIDM_MAX_CONNECTIONS; i++) hidm_free_instance(&hidm_instances[i]);

    hidm_boot_protocol_mode_supported = false;
    hidm_descriptor = NULL;
    hidm_descriptor_len = 0;
    hidm_accept_shorter_hid_reports = false;
    hidm_cid = 0;
}

void hidm_accept_truncated_hid_reports(bool accept_truncated){
    hidm_accept_shorter_hid_reports = accept_truncated;
}

/**
 * @brief Register callback for the HID Device client. 
 * @param callback
 */
void hidm_register_packet_handler(btstack_packet_handler_t callback){
    hidm_callback = callback;
}

void hidm_register_report_request_callback(int (*callback)(uint16_t hid_cid, hid_report_type_t report_type, uint16_t report_id, int * out_report_size, uint8_t * out_report)){
    if (callback == NULL){
        callback = dummy_write_report;
    }
    hci_device_get_report = callback;
}

void hidm_register_set_report_callback(void (*callback)(uint16_t hid_cid, hid_report_type_t report_type, int report_size, uint8_t * report)){
    if (callback == NULL){
        callback = dummy_set_report;
    }
    hci_device_set_report = callback;
}

void hidm_register_report_data_callback(void (*callback)(uint16_t cid, hid_report_type_t report_type, uint16_t report_id, int report_size, uint8_t * report)){
    if (callback == NULL){
        callback = dummy_report_data;
    }
    hci_device_report_data = callback;
}


/**
 * @brief Request can send now event to send HID Report
 * @param hid_cid
 */
void hidm_request_can_send_now_event(uint16_t hid_cid){
    hidm_t * hid_device = hidm_get_instance_for_hid_cid(hid_cid);
    if (!hid_device || !hid_device->interrupt_cid) return;
    hid_device->user_request_can_send_now = 1;
    l2cap_request_can_send_now_event(hid_device->interrupt_cid);
}

/**
 * @brief Send HID message on interrupt channel
 * @param hid_cid
 */
void hidm_send_interrupt_message(uint16_t hid_cid, const uint8_t * message, uint16_t message_len){
    hidm_t * hid_device = hidm_get_instance_for_hid_cid(hid_cid);
    if (!hid_device || !hid_device->interrupt_cid) return;
    l2cap_send(hid_device->interrupt_cid, (uint8_t*) message, message_len);
    if (hid_device->user_request_can_send_now){
        l2cap_request_can_send_now_event((hid_device->interrupt_cid));
    }
}

/**
 * @brief Send HID message on control channel
 * @param hid_cid
 */
void hidm_send_control_message(uint16_t hid_cid, const uint8_t * message, uint16_t message_len){
    hidm_t * hid_device = hidm_get_instance_for_hid_cid(hid_cid);
    if (!hid_device || !hid_device->control_cid) return;
    l2cap_send(hid_device->control_cid, (uint8_t*) message, message_len);
    hidm_trigger_user_request_if_pending(hid_device);
}

/*
 * @brief Create HID connection to HID Host
 * @param addr
 * @param hid_cid to use for other commands
 * @result status
 */
uint8_t hidm_connect(bd_addr_t addr, uint16_t * hid_cid){
    if (hidm_provide_existing(addr)) return ERROR_CODE_COMMAND_DISALLOWED;   // already (being) connected
    hidm_t * hid_device = hidm_create_instance();
    if (!hid_device){
        log_error("hidm_connect: could not create a hid device instace");
        return BTSTACK_MEMORY_ALLOC_FAILED; 
    }

    // setup instance
    hidm_setup_instance(hid_device, addr);
    *hid_cid = hid_device->cid;

    // create l2cap control using fixed HID L2CAP PSM
    log_info("Create outgoing HID Control");
    uint8_t status = l2cap_create_channel(packet_handler, hid_device->bd_addr, PSM_HID_CONTROL, l2cap_max_mtu(), &hid_device->control_cid);
    if (status != ERROR_CODE_SUCCESS) hidm_free_instance(hid_device);
    return status;
}

/*
 * @brief Disconnect from HID Host
 * @param hid_cid
 * @result status
 */
void hidm_disconnect_interrupt_channel(uint16_t hid_cid){
    hidm_t * hid_device = hidm_get_instance_for_hid_cid(hid_cid);
    if (!hid_device){
        log_error("hidm_disconnect_interrupt_channel: could not find hid device instace");
        return;
    }
    log_info("Disconnect from interrupt channel HID Host");
    if (hid_device->interrupt_cid){
        l2cap_disconnect(hid_device->interrupt_cid);
    }
}

void hidm_disconnect_control_channel(uint16_t hid_cid){
    hidm_t * hid_device = hidm_get_instance_for_hid_cid(hid_cid);
    if (!hid_device){
        log_error("hidm_disconnect_control_channel: could not find hid device instace");
        return;
    }
    log_info("Disconnect from control channel HID Host");
    if (hid_device->control_cid){
        l2cap_disconnect(hid_device->control_cid);
    }
}

void hidm_disconnect(uint16_t hid_cid){
    hidm_t * hid_device = hidm_get_instance_for_hid_cid(hid_cid);
    if (!hid_device){
        log_error("hidm_disconnect: could not find hid device instace");
        return;
    }
    log_info("Disconnect from HID Host");
    if (hid_device->interrupt_cid){
        l2cap_disconnect(hid_device->interrupt_cid);
    }
    if (hid_device->control_cid){
        l2cap_disconnect(hid_device->control_cid);
        }
}

int hidm_in_boot_protocol_mode(uint16_t hid_cid){
    hidm_t * hid_device = hidm_get_instance_for_hid_cid(hid_cid);
    if (!hid_device){
        log_error("hidm_in_boot_protocol_mode: could not find hid device instace");
        return 0;
    }
    return hid_device->protocol_mode == HID_PROTOCOL_MODE_BOOT;
}
