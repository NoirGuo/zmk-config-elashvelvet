/* SPDX-License-Identifier: MIT
 * Shared mode-journal writer for the dual-image left half.
 */
#include <errno.h>
#include <string.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/logging/log.h>
#include "../policy.h"
#include "../left_layout.h"

LOG_MODULE_REGISTER(velvet_left_mode, CONFIG_ZMK_LOG_LEVEL);

static bool left_slot_ready(unsigned mode) {
    const struct velvet_image_table *t = (const void *)VELVET_LEFT_SELECTOR_META;
    if (t->magic != VELVET_META_MAGIC || t->version != 1 || t->count != 2) return false;
    const struct velvet_image_descriptor *d = &t->image[mode];
    uint32_t base = mode ? VELVET_LEFT_SLOT_B_START : VELVET_LEFT_SLOT_A_START;
    uint32_t end = mode ? VELVET_LEFT_SLOT_B_LIMIT : VELVET_LEFT_SLOT_A_LIMIT;
    if (d->mode != mode || d->base != base || d->length < 8 || d->length > end - base) return false;
    const uint32_t *v = (const void *)base;
    return velvet_vector_valid(v[0], v[1], base, base + d->length) &&
           velvet_crc32((const void *)base, d->length) == d->crc;
}

int velvet_left_reboot_to(unsigned mode) {
    if (mode > 1) return -EINVAL;
    if (!left_slot_ready(mode)) {
        LOG_WRN("Left slot %u not valid", mode);
        return -ENOEXEC;
    }
    const struct device *flash = FIXED_PARTITION_DEVICE(velvet_dual_mode);
    if (!device_is_ready(flash)) return -ENODEV;
    uint32_t value = VELVET_MODE_MAGIC | mode;
    uint32_t record[2] = {value, ~value};
    uint32_t old[2];
    off_t at;
    for (at = VELVET_LEFT_MODE_JOURNAL; at < VELVET_LEFT_MODE_JOURNAL + VELVET_LEFT_PAGE_SIZE; at += 8) {
        int err = flash_read(flash, at, old, sizeof(old));
        if (err) return err;
        if (old[0] == UINT32_MAX && old[1] == UINT32_MAX) break;
    }
    if (at == VELVET_LEFT_MODE_JOURNAL + VELVET_LEFT_PAGE_SIZE) {
        int err = flash_erase(flash, VELVET_LEFT_MODE_JOURNAL, VELVET_LEFT_PAGE_SIZE);
        if (err) return err;
        at = VELVET_LEFT_MODE_JOURNAL;
    }
    int err = flash_write(flash, at, record, sizeof(record));
    if (err) return err;
    err = flash_read(flash, at, old, sizeof(old));
    if (err || memcmp(old, record, sizeof(old))) return err ? err : -EIO;
    sys_reboot(SYS_REBOOT_COLD);
    return 0;
}
