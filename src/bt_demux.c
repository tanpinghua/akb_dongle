// Shares the HID L2CAP PSMs between BTstack's hid_host and hid_device (see bt_demux.h).

#include <stdio.h>
#include "bt_demux.h"

uint8_t __real_l2cap_register_service(btstack_packet_handler_t handler, uint16_t psm, uint16_t mtu,
                                      gap_security_level_t security_level);
uint8_t __wrap_l2cap_register_service(btstack_packet_handler_t handler, uint16_t psm, uint16_t mtu,
                                      gap_security_level_t security_level);

static bt_demux_side_t registering = BT_DEMUX_KEYBOARD;
static btstack_packet_handler_t side_handler[BT_DEMUX_COUNT];
static bool registered_control, registered_interrupt;

// Incoming channels and the side they belong to. A channel that is declined before it
// opens gets no "closed" event, so entries are also reused round-robin when full.
#define MAX_CHANNELS 8
static struct {
    uint16_t cid;    // L2CAP local channel id, 0 = free
    uint8_t  side;
} channels[MAX_CHANNELS];
static unsigned next_slot;

static void remember(uint16_t cid, bt_demux_side_t side) {
    int slot = -1;
    for (int i = 0; i < MAX_CHANNELS; i++) {
        if (channels[i].cid == cid) { slot = i; break; }
        if (slot < 0 && channels[i].cid == 0) slot = i;
    }
    if (slot < 0) {
        slot = (int)next_slot;
        next_slot = (next_slot + 1) % MAX_CHANNELS;
    }
    channels[slot].cid = cid;
    channels[slot].side = (uint8_t)side;
}

static int side_of(uint16_t cid) {
    if (cid == 0) return -1;
    for (int i = 0; i < MAX_CHANNELS; i++) {
        if (channels[i].cid == cid) return channels[i].side;
    }
    return -1;
}

static void forget(uint16_t cid) {
    for (int i = 0; i < MAX_CHANNELS; i++) {
        if (channels[i].cid == cid) channels[i].cid = 0;
    }
}

static void demux_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    uint16_t cid = channel;   // data packets: the local channel id
    int side = -1;
    bool done = false;

    if (packet_type == HCI_EVENT_PACKET) {
        cid = 0;
        switch (hci_event_packet_get_type(packet)) {
            case L2CAP_EVENT_INCOMING_CONNECTION: {
                bd_addr_t addr;
                l2cap_event_incoming_connection_get_address(packet, addr);
                cid = l2cap_event_incoming_connection_get_local_cid(packet);
                side = bt_demux_side_for(addr);
                remember(cid, (bt_demux_side_t)side);
                break;
            }
            case L2CAP_EVENT_CHANNEL_OPENED:
                cid = l2cap_event_channel_opened_get_local_cid(packet);
                done = l2cap_event_channel_opened_get_status(packet) != ERROR_CODE_SUCCESS;
                break;
            case L2CAP_EVENT_CHANNEL_CLOSED:
                cid = l2cap_event_channel_closed_get_local_cid(packet);
                done = true;
                break;
            case L2CAP_EVENT_CAN_SEND_NOW:
                cid = l2cap_event_can_send_now_get_local_cid(packet);
                break;
            default:
                break;
        }
    }

    if (side < 0) side = side_of(cid);
    if (side >= 0 && side_handler[side]) {
        side_handler[side](packet_type, channel, packet, size);
    }
    if (done) forget(cid);
}

void bt_demux_begin(bt_demux_side_t side) {
    registering = side;
}

uint8_t __wrap_l2cap_register_service(btstack_packet_handler_t handler, uint16_t psm, uint16_t mtu,
                                      gap_security_level_t security_level) {
    bool *registered;
    if (psm == BLUETOOTH_PSM_HID_CONTROL) {
        registered = &registered_control;
    } else if (psm == BLUETOOTH_PSM_HID_INTERRUPT) {
        registered = &registered_interrupt;
    } else {
        return __real_l2cap_register_service(handler, psm, mtu, security_level);
    }
    side_handler[registering] = handler;
    if (*registered) return ERROR_CODE_SUCCESS;
    *registered = true;
    // MTU: the larger of the two (hid_host asks for 0xffff, hid_device for 100)
    return __real_l2cap_register_service(demux_handler, psm, 0xffff, security_level);
}
