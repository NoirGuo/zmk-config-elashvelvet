/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/retention/bootmode.h>
#include <zephyr/logging/log.h>
#if IS_ENABLED(CONFIG_ZMK_STUDIO)
#include <zmk/studio/custom.h>
#include <pb_encode.h>
#endif
#include "../policy.h"
#include "../auto.h"
#if CONFIG_VELVET_DUAL_SLOT == 1
#include <zmk/endpoints.h>
#include "../../../src/keymap_sync/ks_host.h"
#endif
LOG_MODULE_REGISTER(velvet_dual, CONFIG_ZMK_LOG_LEVEL);
BUILD_ASSERT(FIXED_PARTITION_OFFSET(velvet_dual_mode) == VELVET_MODE_JOURNAL);
BUILD_ASSERT(FIXED_PARTITION_OFFSET(code_partition) ==
             (CONFIG_VELVET_DUAL_SLOT ? VELVET_SLOT_B_START : VELVET_SLOT_A_START));
BUILD_ASSERT(FIXED_PARTITION_SIZE(velvet_dual_mode) == VELVET_PAGE_SIZE);
BUILD_ASSERT(FIXED_PARTITION_SIZE(storage_partition) ==
             (CONFIG_VELVET_DUAL_SLOT ? 0x4000 : 0x8000));
BUILD_ASSERT(FIXED_PARTITION_OFFSET(storage_partition) ==
             (CONFIG_VELVET_DUAL_SLOT ? VELVET_SLOT_B_NVS : VELVET_SLOT_A_NVS));
static int action, last_error;
/* Goes into the journal with standalone mode. */
static bool hold_next;
#if IS_ENABLED(CONFIG_ZMK_STUDIO)
static uint8_t response[32];
static size_t response_size;
#endif
static struct velvet_chord_state chord;
static bool image_ready(unsigned mode) {
    const struct velvet_image_table *t = (const void *)VELVET_SELECTOR_META;
    if (t->magic != VELVET_META_MAGIC || t->version != 1 || t->count != 2) return false;
    const struct velvet_image_descriptor *d = &t->image[mode];
    uint32_t base = mode ? VELVET_SLOT_B_START : VELVET_SLOT_A_START;
    uint32_t end = mode ? VELVET_SLOT_B_LIMIT : VELVET_SLOT_A_LIMIT;
    if (d->mode != mode || d->base != base || d->length < 8 || d->length > end - base) return false;
    const uint32_t *v = (const void *)base;
    return velvet_vector_valid(v[0], v[1], base, base + d->length) &&
           velvet_crc32((const void *)base, d->length) == d->crc;
}
static int store_mode(unsigned mode, bool hold) {
    const struct device *flash = FIXED_PARTITION_DEVICE(velvet_dual_mode);
    if (!device_is_ready(flash)) return -ENODEV;
    uint32_t value = VELVET_MODE_MAGIC | mode | (mode && hold ? VELVET_MODE_HOLD : 0);
    uint32_t record[2] = {value, ~value};
    uint32_t old[2]; off_t at;
    for (at = VELVET_MODE_JOURNAL; at < VELVET_MODE_JOURNAL + VELVET_PAGE_SIZE; at += 8) {
        int err = flash_read(flash, at, old, sizeof(old));
        if (err) return err;
        if (old[0] == UINT32_MAX && old[1] == UINT32_MAX) break;
    }
    if (at == VELVET_MODE_JOURNAL + VELVET_PAGE_SIZE) {
        int err = flash_erase(flash, VELVET_MODE_JOURNAL, VELVET_PAGE_SIZE);
        if (err) return err;
        at = VELVET_MODE_JOURNAL;
    }
    int err = flash_write(flash, at, record, sizeof(record));
    if (err) return err;
    err = flash_read(flash, at, old, sizeof(old));
    return err ? err : memcmp(old, record, sizeof(old)) ? -EIO : 0;
}
static void perform_action(struct k_work *work) {
    ARG_UNUSED(work);
    int err;
    if (action == 2) {
        err = bootmode_set(BOOT_MODE_TYPE_BOOTLOADER);
    } else {
        unsigned next = CONFIG_VELVET_DUAL_SLOT ^ 1;
        err = image_ready(next) ? 0 : -ENOEXEC;
#if CONFIG_VELVET_DUAL_SLOT == 1
        /* Release held keys first: the export may take a moment. */
        if (!err) { zmk_endpoint_clear_reports(); ks_before_mode_switch(); }
#endif
        if (!err) err = store_mode(next, hold_next);
    }
    last_error = err;
    if (err) { LOG_ERR("Mode/boot request failed: %d", err); return; }
#if CONFIG_VELVET_DUAL_SLOT == 1
    zmk_endpoint_clear_reports();
#endif
    sys_reboot(SYS_REBOOT_COLD);
}
K_WORK_DELAYABLE_DEFINE(action_work, perform_action);
static void schedule_action(int requested) {
    action = requested;
    k_work_reschedule(&action_work, K_MSEC(100));
}
#if CONFIG_VELVET_DUAL_SLOT == 1
bool velvet_mode_held(void) {
    return velvet_read_record((const void *)VELVET_MODE_JOURNAL, VELVET_PAGE_SIZE / 4) &
           VELVET_MODE_HOLD;
}
void velvet_auto_go_dongle(void) { schedule_action(1); }
#else
/* Leave Dongle mode when a key is pressed and the Nano stays unreachable.
 * Without a key nothing happens, so an idle keyboard never restarts. */
extern bool velvet_esb_connected(void);
static uint32_t last_ok;
static bool linked_once;
static void watch_link(struct k_work *work);
static void fall_back(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(watch_work, watch_link);
static K_WORK_DELAYABLE_DEFINE(fallback_work, fall_back);
static void watch_link(struct k_work *work) {
    ARG_UNUSED(work);
    if (velvet_esb_connected()) {
        last_ok = k_uptime_get_32();
        linked_once = true;
    }
    k_work_reschedule(&watch_work, K_MSEC(250));
}
static bool dongle_lost(void) {
    return !velvet_esb_connected() && velvet_dongle_lost(linked_once, k_uptime_get_32(), last_ok);
}
__attribute__((used, noinline))
static void fall_back(struct k_work *work) {
    ARG_UNUSED(work);
    if (!dongle_lost()) return;
    if (chord.held) { /* Also lets the mode shortcut finish first. */
        k_work_reschedule(&fallback_work, K_MSEC(50));
        return;
    }
    /* Automatic fallback always prefers Dongle mode once the Nano is back;
     * only a manual switch holds standalone mode. */
    hold_next = false;
    action = 1;
    k_work_reschedule(&action_work, K_NO_WAIT);
}
static int watch_init(void) {
    k_work_schedule(&watch_work, K_NO_WAIT);
    return 0;
}
SYS_INIT(watch_init, APPLICATION, 95);
#endif
/* Physical right top row: hold column 0, add column 5 for two seconds,
 * release both. Independent of keymap/DYA and of the wireless connection. */
__attribute__((used, noinline))
bool velvet_dual_matrix_event(uint32_t row, uint32_t col, bool pressed) {
    if (row >= 5 || col >= 6) return false;
    if (pressed) k_work_cancel_delayable(&action_work);
#if CONFIG_VELVET_DUAL_SLOT == 0
    if (pressed && dongle_lost()) k_work_schedule(&fallback_work, K_MSEC(VELVET_FALLBACK_CONFIRM_MS));
#endif
    bool toggle;
    bool swallow = velvet_chord_event(&chord, row * 6 + col, pressed,
                                      k_uptime_get(), &toggle);
    if (toggle) { hold_next = true; schedule_action(1); }
    return swallow;
}
#if IS_ENABLED(CONFIG_ZMK_STUDIO)
static bool encode_info(pb_ostream_t *s, const pb_field_t *f, void *const *arg) {
    ARG_UNUSED(arg);
    return pb_encode_tag_for_field(s, f) && pb_encode_varint(s, response_size + 2) &&
           pb_encode_tag(s, PB_WT_STRING, 1) && pb_encode_string(s, response, response_size);
}
static bool mode_rpc(const zmk_custom_CallRequest *req, pb_callback_t *res) {
    if (req->payload.size != 2 || req->payload.bytes[0] != 8 ||
        req->payload.bytes[1] < 1 || req->payload.bytes[1] > 6) return false;
    if (req->payload.bytes[1] == 6) {
#if CONFIG_VELVET_DUAL_SLOT == 1 && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
        extern void velvet_host_central_diag(uint8_t out[16]);
        velvet_host_central_diag(response);
        response_size = 16;
        res->funcs.encode = encode_info; res->arg = NULL; return true;
#else
        return false;
#endif
    }
    if (req->payload.bytes[1] == 5) {
#if CONFIG_VELVET_DUAL_SLOT == 1 && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
        extern int velvet_host_clear_split_bond(void);
        int rc = velvet_host_clear_split_bond();
        sys_put_le32((uint32_t)rc, response);
        response_size = 4;
        res->funcs.encode = encode_info; res->arg = NULL; return true;
#else
        return false;
#endif
    }
    if (req->payload.bytes[1] == 4) {
#if CONFIG_VELVET_DUAL_SLOT == 1
        extern void velvet_auto_diag_read(uint8_t out[24]);
        velvet_auto_diag_read(response);
        response_size = 24;
        res->funcs.encode = encode_info; res->arg = NULL; return true;
#else
        return false;
#endif
    }
    if (req->payload.bytes[1] == 3) {
#if CONFIG_VELVET_DUAL_SLOT == 1
        /* Why the previous run restarted itself. All zero means it did not. */
        extern size_t velvet_recovery_read(uint8_t *out, size_t size);
        response_size = velvet_recovery_read(response, sizeof(response));
        res->funcs.encode = encode_info; res->arg = NULL; return true;
#else
        return false;
#endif
    }
    response_size = 16;
    if (req->payload.bytes[1] == 2) { hold_next = true; schedule_action(1); }
    memset(response, 0, sizeof(response)); response[0] = 1;
#if CONFIG_VELVET_DUAL_SLOT == 1 && IS_ENABLED(CONFIG_ZMK_SPLIT_ESB)
    extern void velvet_esb_diagnostics(uint8_t *out);
    uint8_t status[7] = {0};
    velvet_esb_diagnostics(status);
    memcpy(response + 12, status, 4);
#elif CONFIG_VELVET_DUAL_SLOT == 1
    extern void velvet_host_link_status(uint8_t *out);
    velvet_host_link_status(response + 12);
#endif
    response[1] = CONFIG_VELVET_DUAL_SLOT;
    response[2] = velvet_read_mode((const void *)VELVET_MODE_JOURNAL, VELVET_PAGE_SIZE / 4);
    response[3] = velvet_read_record((const void *)VELVET_MODE_JOURNAL, VELVET_PAGE_SIZE / 4) >> 1;
    sys_put_le32((uint32_t)last_error, response + 4);
    sys_put_le32(k_uptime_get_32(), response + 8);
    res->funcs.encode = encode_info; res->arg = NULL; return true;
}
static struct zmk_rpc_custom_subsystem_meta meta = {
    ZMK_RPC_CUSTOM_SUBSYSTEM_UI_URLS(), .security = ZMK_STUDIO_RPC_HANDLER_UNSECURED,
};
ZMK_RPC_CUSTOM_SUBSYSTEM(velvet_dual_mode, &meta, mode_rpc);

#endif
