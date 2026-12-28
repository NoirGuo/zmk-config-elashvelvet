/* SPDX-License-Identifier: MIT
 * Standalone image: listen for the Nano now and then, and return to Dongle
 * mode when it is plugged into a running computer. */
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/usb.h>
#include "../auto.h"

LOG_MODULE_REGISTER(velvet_auto, CONFIG_ZMK_LOG_LEVEL);

#define START_MS 5000
#define QUIET_MS 3000u
#define LISTEN_MS 2000
#define REST_MS 3000

#if IS_ENABLED(CONFIG_ZMK_SPLIT_ESB)
extern void velvet_wake_radio(void);
#else
static inline void velvet_wake_radio(void) {}
#endif
extern bool ks_unsaved(void);
static atomic_t scanning, heard, last_key, held_lo, held_hi;
static atomic_t diag_scans, diag_reports, diag_mfg_ab, diag_heard, diag_err;
static atomic_t diag_last_byte3, diag_last_len;
static atomic_t diag_flags;
static atomic_t diag_left_uuid, diag_left_type, diag_left_rssi;
static K_SEM_DEFINE(finish, 0, 1);

void velvet_auto_left_diag(uint8_t out[6]);
void velvet_auto_left_diag(uint8_t out[6]) {
    uint32_t cnt = (uint32_t)atomic_get(&diag_left_uuid);
    memcpy(out, &cnt, 4);
    out[4] = (uint8_t)atomic_get(&diag_left_type);
    out[5] = (uint8_t)atomic_get(&diag_left_rssi);
}

void velvet_auto_diag_read(uint8_t out[24]);
void velvet_auto_diag_read(uint8_t out[24]) {
    uint32_t words[5] = {
        (uint32_t)atomic_get(&diag_scans),
        (uint32_t)atomic_get(&diag_reports),
        (uint32_t)atomic_get(&diag_mfg_ab),
        (uint32_t)atomic_get(&diag_heard),
        (uint32_t)atomic_get(&diag_err),
    };
    memcpy(out, words, sizeof(words));
    out[20] = (uint8_t)atomic_get(&diag_flags);
    out[21] = (uint8_t)atomic_get(&diag_last_byte3);
    out[22] = (uint8_t)atomic_get(&diag_last_len);
    out[23] = (uint8_t)velvet_mode_held();
}

/* Read by the ESB grant callback: yield short gaps only during a scan. */
bool velvet_host_scanning(void);
bool velvet_host_scanning(void) { return atomic_get(&scanning) != 0; }

static void end_listening(void) {
    if (!atomic_set(&scanning, 0)) return;
    velvet_wake_radio();
    k_sem_give(&finish);
}
/* Keys from either half. The first one gives the radio back at once. */
static int on_key(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev && ev->position < 64) {
        atomic_t *word = ev->position < 32 ? &held_lo : &held_hi;
        atomic_val_t bit = (atomic_val_t)(1u << (ev->position & 31u));
        if (ev->state) atomic_or(word, bit);
        else atomic_and(word, ~bit);
    }
    atomic_set(&last_key, (atomic_val_t)k_uptime_get_32());
    end_listening();
    return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(velvet_auto, on_key);
ZMK_SUBSCRIPTION(velvet_auto, zmk_position_state_changed);

struct scan_ctx { bool found_nano; bool found_left; };
static bool find_frame(struct bt_data *data, void *user) {
    struct scan_ctx *ctx = user;
    if (data->type == BT_DATA_MANUFACTURER_DATA) {
        if (data->data_len >= 4 && data->data[0] == 0xff &&
            data->data[1] == 0xff && data->data[2] == 0xab) {
            atomic_inc(&diag_mfg_ab);
            atomic_set(&diag_last_byte3, data->data[3]);
            atomic_set(&diag_last_len, data->data_len);
        }
        if (velvet_is_nano_frame(data->data, data->data_len)) {
            ctx->found_nano = true;
        }
    } else if (data->type == BT_DATA_UUID128_ALL || data->type == BT_DATA_UUID128_SOME) {
        static const uint8_t left_uuid[] = {
            0x8a, 0x61, 0x47, 0xb0, 0x24, 0x99, 0x4f, 0x82,
            0x9a, 0xe1, 0x5b, 0xc7, 0x11, 0x6e, 0x40, 0x02,
        };
        if (data->data_len % sizeof(left_uuid) == 0) {
            for (unsigned i = 0; i < data->data_len; i += sizeof(left_uuid)) {
                if (!memcmp(data->data + i, left_uuid, sizeof(left_uuid))) {
                    ctx->found_left = true;
                    break;
                }
            }
        }
    }
    return true;
}
static void on_report(const struct bt_le_scan_recv_info *info, struct net_buf_simple *data) {
    atomic_inc(&diag_reports);
    /* Parsing consumes the buffer. Leave the original for other listeners. */
    struct net_buf_simple copy = *data;
    struct scan_ctx ctx = {0};
    bt_data_parse(&copy, find_frame, &ctx);
    if (ctx.found_left) {
        atomic_inc(&diag_left_uuid);
        atomic_set(&diag_left_type, info ? info->adv_type : 0xff);
        atomic_set(&diag_left_rssi, info ? (atomic_val_t)(int8_t)info->rssi : 0);
    }
    if (!ctx.found_nano) return;
    atomic_inc(&diag_heard);
    atomic_set(&heard, 1);
    end_listening();
}
static struct bt_le_scan_cb callbacks = {.recv = on_report};

static bool typed_recently(void) {
    return atomic_get(&held_lo) || atomic_get(&held_hi) ||
           k_uptime_get_32() - (uint32_t)atomic_get(&last_key) < QUIET_MS;
}
/* 1: heard the Nano, 0: listened to the end without it, negative: no result. */
static int listen(void) {
#if !IS_ENABLED(CONFIG_ZMK_SPLIT_ESB)
    /* In pure BLE Split host mode, central.c already runs the scanner and
     * delivers every report to our registered callback. Do not contend with it. */
    atomic_set(&heard, 0);
    k_sem_reset(&finish);
    bool cut = typed_recently() || k_sem_take(&finish, K_MSEC(LISTEN_MS)) == 0;
    if (atomic_get(&heard)) return 1;
    return cut ? -EINTR : 0;
#else
    static bool running;
    int err;
    if (running) {
        err = bt_le_scan_stop();
        if (err && err != -EALREADY) return err;
        running = false;
    }
    /* Nano puts its manufacturer frame in piggyback_sd (scan response) when
     * BT_LE_ADV_OPT_FORCE_NAME_IN_AD is enabled, so passive scan never sees it. */
    const struct bt_le_scan_param param = {
        .type = BT_LE_SCAN_TYPE_ACTIVE, .interval = 48, .window = 48,
    };
    atomic_set(&heard, 0);
    k_sem_reset(&finish);
    err = bt_le_scan_start(&param, NULL);
    if (err) { atomic_set(&diag_err, err); return err; }
    atomic_inc(&diag_scans);
    running = true;
    atomic_set(&scanning, 1);
    /* A key pressed while the scan was starting did not see "scanning". */
    bool cut = typed_recently() || k_sem_take(&finish, K_MSEC(LISTEN_MS)) == 0;
    atomic_set(&scanning, 0);
    velvet_wake_radio();
    err = bt_le_scan_stop();
    if (!err || err == -EALREADY) running = false;
    if (atomic_get(&heard)) return 1;
    return cut ? -EINTR : 0;
#endif
}

__attribute__((used, noinline))
void velvet_auto_run(void *a, void *b, void *c) {
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    bt_le_scan_cb_register(&callbacks);
    for (;;) {
        /* Stay put when chosen by hand or while typing. A charging cable
         * should not block returning to Dongle; unsaved Studio edits still do. */
        bool held = velvet_mode_held();
        bool typed = typed_recently();
        bool usb = zmk_usb_is_hid_ready();
        atomic_set(&diag_flags, (held ? 1 : 0) | (typed ? 2 : 0) | (usb ? 4 : 0) |
                   (ks_unsaved() ? 8 : 0));
        if (held || typed) {
            k_sleep(K_SECONDS(1));
            continue;
        }
        int result = listen();
        if (result < 0) {
            if (result != -EINTR) {
                atomic_set(&diag_err, result);
                LOG_WRN("Nano search failed (%d)", result);
            }
            k_sleep(K_SECONDS(1));
            continue;
        }
        if (velvet_presence(velvet_mode_held(), result) == VELVET_GO_DONGLE) {
            bool unsaved = ks_unsaved();
            bool recent = typed_recently();
            atomic_set(&diag_flags, (recent ? 2 : 0) | (unsaved ? 8 : 0) | 16);
            if (!unsaved && !recent) {
                /* Never drop edits that Studio has not saved yet. */
                velvet_auto_go_dongle();
            }
        }
        k_sleep(K_MSEC(REST_MS));
    }
}
/* HCI calls may wait for the controller. Keep them off the system workqueue. */
K_THREAD_DEFINE(velvet_auto_tid, 4096, velvet_auto_run, NULL, NULL, NULL,
                K_LOWEST_APPLICATION_THREAD_PRIO, 0, START_MS);
