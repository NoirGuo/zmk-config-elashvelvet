/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include "ks_logic.h"

BUILD_ASSERT(KS_FLASH % KS_PAGE_SIZE == 0 && KS_FLASH + KS_PAGES * KS_PAGE_SIZE == KS_FLASH_END);

const struct ks_page *ks_page_at(unsigned page) {
    return (const struct ks_page *)(KS_FLASH + page * KS_PAGE_SIZE);
}
/* Named in the map file, which CI checks, despite LTO. */
__attribute__((used, noinline))
int ks_page_store(unsigned page, struct ks_page *p) {
    const struct device *flash = DEVICE_DT_GET(DT_CHOSEN(zephyr_flash_controller));
    off_t at = KS_FLASH + page * KS_PAGE_SIZE;
    if (page >= KS_PAGES) return -EINVAL;
    if (!device_is_ready(flash)) return -ENODEV;
    p->magic = KS_MAGIC; p->kind = page; p->crc = ks_page_crc(p);
    int err = flash_erase(flash, at, KS_PAGE_SIZE);
    if (!err) err = flash_write(flash, at, p, sizeof(*p));
    return err ? err : ks_page_ok(ks_page_at(page), page) ? 0 : -EIO;
}
