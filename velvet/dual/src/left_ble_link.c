/* SPDX-License-Identifier: MIT
 * Pure BLE Split left-half image (Slot B): connects to standalone Velvet Pro
 * with zero ESB / MPSL timeslot swapping.
 */
#include <errno.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include "../auto.h"
#include "../link.h"

LOG_MODULE_REGISTER(velvet_left_ble, CONFIG_ZMK_LOG_LEVEL);

extern int velvet_left_reboot_to(unsigned mode);
extern int velvet_left_select_identity(uint8_t identity);

static atomic_t connected, host_seen, host_last_ms, nano_seen, id_ready, last_err;
static atomic_t conn_cnt, disc_reason, sec_lvl, sec_err;
static uint32_t disc_ms;

void velvet_left_ble_diag(int *out_err, uint8_t *out_flags);
void velvet_left_ble_diag(int *out_err, uint8_t *out_flags) {
    *out_err = (int)atomic_get(&last_err);
    *out_flags = (atomic_get(&id_ready) ? 1u : 0u) |
                 (atomic_get(&host_seen) ? 2u : 0u) |
                 (atomic_get(&nano_seen) ? 4u : 0u);
}

void velvet_left_ble_link_diag(uint8_t *out_conn, uint16_t *out_reason,
                               uint8_t *out_sec_lvl, uint8_t *out_sec_err);
void velvet_left_ble_link_diag(uint8_t *out_conn, uint16_t *out_reason,
                               uint8_t *out_sec_lvl, uint8_t *out_sec_err) {
    *out_conn = (uint8_t)atomic_get(&conn_cnt);
    *out_reason = (uint16_t)atomic_get(&disc_reason);
    *out_sec_lvl = (uint8_t)atomic_get(&sec_lvl);
    *out_sec_err = (uint8_t)atomic_get(&sec_err);
}

static void on_connected(struct bt_conn *conn, uint8_t err) {
    ARG_UNUSED(conn);
    if (!err) {
        atomic_set(&connected, 1);
        atomic_inc(&conn_cnt);
    } else {
        atomic_set(&disc_reason, (atomic_val_t)(0x100u | err));
    }
}
static void on_disconnected(struct bt_conn *conn, uint8_t reason) {
    ARG_UNUSED(conn);
    atomic_set(&connected, 0);
    atomic_set(&disc_reason, (atomic_val_t)reason);
    disc_ms = k_uptime_get_32();
}
static void on_security_changed(struct bt_conn *conn, bt_security_t level,
                                enum bt_security_err err) {
    ARG_UNUSED(conn);
    atomic_set(&sec_lvl, (atomic_val_t)level);
    atomic_set(&sec_err, (atomic_val_t)err);
}
BT_CONN_CB_DEFINE(velvet_left_ble_conn_cb) = {
    .connected = on_connected,
    .disconnected = on_disconnected,
    .security_changed = on_security_changed,
};

static bool find_beacon_or_nano(struct bt_data *data, void *user) {
    uint8_t *flags = user;
    if (data->type == BT_DATA_MANUFACTURER_DATA &&
        velvet_is_nano_frame(data->data, data->data_len)) {
        *flags |= 1;
    }
    const uint8_t uuid[] = {VELVET_HOST_BEACON_UUID};
    if ((data->type == BT_DATA_UUID128_ALL || data->type == BT_DATA_UUID128_SOME) &&
        data->data_len % sizeof(uuid) == 0) {
        for (unsigned i = 0; i < data->data_len; i += sizeof(uuid)) {
            if (!memcmp(data->data + i, uuid, sizeof(uuid))) {
                *flags |= 2;
                break;
            }
        }
    }
    return true;
}

static void on_report(const struct bt_le_scan_recv_info *info, struct net_buf_simple *data) {
    ARG_UNUSED(info);
    struct net_buf_simple copy = *data;
    uint8_t flags = 0;
    bt_data_parse(&copy, find_beacon_or_nano, &flags);
    if (flags & 1) atomic_set(&nano_seen, 1);
    if (flags & 2) {
        atomic_set(&host_seen, 1);
        atomic_set(&host_last_ms, (atomic_val_t)k_uptime_get_32());
    }
}
static struct bt_le_scan_cb scan_cb = {.recv = on_report};

static bool ensure_identity(void) {
    if (atomic_get(&id_ready)) return true;
    bt_addr_le_t addrs[2];
    size_t count = ARRAY_SIZE(addrs);
    bt_id_get(addrs, &count);
    if (count < 2) {
        int id = bt_id_create(NULL, NULL);
        if (id < 0) {
            atomic_set(&last_err, id);
            LOG_WRN("Left BLE identity create failed (%d)", id);
            return false;
        }
    }
    int err = velvet_left_select_identity(1);
    if (err) {
        atomic_set(&last_err, err);
        LOG_WRN("Left BLE identity select failed (%d)", err);
        return false;
    }
    atomic_set(&last_err, 0);
    atomic_set(&id_ready, 1);
    return true;
}

static void setup_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(setup_work, setup_work_fn);
static void setup_work_fn(struct k_work *work) {
    ARG_UNUSED(work);
    if (!ensure_identity()) {
        k_work_reschedule(&setup_work, K_MSEC(500));
    }
}

__attribute__((used, noinline))
void velvet_link_start(void) {
    disc_ms = k_uptime_get_32();
    bt_le_scan_cb_register(&scan_cb);
    k_work_schedule(&setup_work, K_NO_WAIT);
}

static void watch_thread(void *a, void *b, void *c) {
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    k_sleep(K_SECONDS(15));
    for (;;) {
        if (!atomic_get(&connected) && ensure_identity()) {
            const struct bt_le_scan_param param = {
                .type = BT_LE_SCAN_TYPE_PASSIVE, .interval = 320, .window = 80,
            };
            atomic_set(&nano_seen, 0);
            if (!bt_le_scan_start(&param, NULL)) {
                k_sleep(K_MSEC(1200));
                (void)bt_le_scan_stop();
            }
            uint32_t now = k_uptime_get_32();
            bool host_alive = atomic_get(&host_seen) &&
                              (uint32_t)(now - (uint32_t)atomic_get(&host_last_ms)) < 10000u;
            /* Return to ESB if Nano is heard, or if standalone host is gone >25s. */
            if (atomic_get(&nano_seen) || (!host_alive && (uint32_t)(now - disc_ms) > 25000u)) {
                (void)velvet_left_reboot_to(0);
            }
        }
        k_sleep(K_SECONDS(5));
    }
}
K_THREAD_DEFINE(velvet_left_ble_watch_tid, 2048, watch_thread, NULL, NULL, NULL,
                K_LOWEST_APPLICATION_THREAD_PRIO, 0, 0);
