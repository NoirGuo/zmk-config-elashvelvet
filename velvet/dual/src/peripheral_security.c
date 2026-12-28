/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(velvet_security, CONFIG_ZMK_LOG_LEVEL);

/* Give the central first chance to encrypt. Both peripheral images have one
 * split link. Look it up at execution time so no stale pointer survives a switch. */
static void request_security(struct bt_conn *conn, void *unused) {
    ARG_UNUSED(unused);
    struct bt_conn_info info;
    if (bt_conn_get_info(conn, &info) || info.role != BT_CONN_ROLE_PERIPHERAL ||
        info.state != BT_CONN_STATE_CONNECTED || bt_conn_get_security(conn) >= BT_SECURITY_L2) {
        return;
    }
    int err = bt_conn_set_security(conn, BT_SECURITY_L2);
    if (err && err != -EALREADY) LOG_WRN("Split security request failed (%d)", err);
}

static void check_link(struct k_work *work) {
    ARG_UNUSED(work);
    bt_conn_foreach(BT_CONN_TYPE_LE, request_security, NULL);
}
static K_WORK_DELAYABLE_DEFINE(link_check, check_link);

static void on_connected(struct bt_conn *conn, uint8_t err) {
    ARG_UNUSED(conn);
    if (!err) k_work_reschedule(&link_check, K_SECONDS(2));
}

BT_CONN_CB_DEFINE(velvet_peripheral_callbacks) = {
    .connected = on_connected,
};
