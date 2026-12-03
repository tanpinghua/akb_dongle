// Read-only USB drive with the configuration tools (see scripts/make_disk_image.py).
// Only present in "drive mode" (usb_set_drive_mode); ejecting it leaves drive mode.

#include <string.h>
#include "tusb.h"
#include "pico/stdlib.h"
#include "usb_hid.h"

#define BLOCK_SIZE 512

// Generated at build time (build/disk_image.c)
extern const uint32_t disk_total_sectors;
extern const uint32_t disk_image_size;
extern const uint8_t disk_image[];

static bool ejected;
static bool leave_pending;
static absolute_time_t leave_at;

void usb_msc_reset(void) {
    ejected = false;
    leave_pending = false;
}

void usb_msc_task(void) {
    if (leave_pending && time_reached(leave_at)) {
        leave_pending = false;
        usb_set_drive_mode(false);
    }
}

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16], uint8_t product_rev[4]) {
    static const char vid[] = "DIY";
    static const char pid[] = "AKB Dongle Files";
    static const char rev[] = "1.0";
    memset(vendor_id, ' ', 8);
    memset(product_id, ' ', 16);
    memset(product_rev, ' ', 4);
    memcpy(vendor_id, vid, strlen(vid));
    memcpy(product_id, pid, strlen(pid));
    memcpy(product_rev, rev, strlen(rev));
}

bool tud_msc_test_unit_ready_cb(uint8_t lun) {
    if (ejected) {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00);  // medium not present
        return false;
    }
    return true;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count, uint16_t *block_size) {
    *block_count = disk_total_sectors;
    *block_size = BLOCK_SIZE;
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject) {
    if (load_eject && !start) {
        // Host ejected the drive: hide it shortly after (let the host finish first)
        ejected = true;
        leave_pending = true;
        leave_at = make_timeout_time_ms(500);
    }
    return true;
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer, uint32_t bufsize) {
    if (lba >= disk_total_sectors) return -1;
    uint32_t pos = lba * BLOCK_SIZE + offset;
    uint8_t *out = buffer;
    for (uint32_t i = 0; i < bufsize; i++, pos++) {
        out[i] = pos < disk_image_size ? disk_image[pos] : 0;
    }
    return (int32_t)bufsize;
}

bool tud_msc_is_writable_cb(uint8_t lun) {
    return false;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer, uint32_t bufsize) {
    tud_msc_set_sense(lun, SCSI_SENSE_DATA_PROTECT, 0x27, 0x00);  // write protected
    return -1;
}

int32_t tud_msc_scsi_cb(uint8_t lun, const uint8_t scsi_cmd[16], void *buffer, uint16_t bufsize) {
    switch (scsi_cmd[0]) {
        case 0x35:  // SYNCHRONIZE CACHE (10): nothing to do on a read-only disk
            return 0;
        default:
            tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0x00);  // invalid command
            return -1;
    }
}
