"""Read-only split-link snapshots; do not change pairing or scan policy."""
from pathlib import Path
import sys


def replace(path, old, new, marker):
    text = path.read_text()
    if marker in text:
        return
    if text.count(old) != 1:
        raise ValueError(f"Expected one diagnostic anchor: {path}: {old!r}")
    path.write_text(text.replace(old, new, 1))


def central(app):
    path = Path(app) / "src/split/bluetooth/central.c"
    replace(path, "    confirm_peripheral_slot_conn(conn);",
            "    velvet_smp_status(conn, true);\n    confirm_peripheral_slot_conn(conn);",
            "velvet_smp_status(conn, true)")
    replace(path, "static bool is_scanning = false;", """static bool is_scanning = false;
/* SPLIT_LINK_DIAGNOSTICS: observation only, no transport state changes. */
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/atomic.h>
static atomic_t link_scan_error, link_scan_attempts, link_connect_error;

extern uint32_t velvet_smp_status(struct bt_conn *conn, bool reset);
struct velvet_snapshot { uint8_t *out; uint8_t *trace; uint8_t *detail; };
static void link_snapshot_conn(struct bt_conn *conn, void *data) {
    struct velvet_snapshot *snapshot = data;
    uint8_t *out = snapshot->out;
    struct bt_conn_info info;
    if (bt_conn_get_info(conn, &info)) return;
    for (unsigned i = 0; i < MIN(3, ZMK_SPLIT_BLE_PERIPHERAL_COUNT); i++) {
        if (peripherals[i].conn != conn) continue;
        uint8_t *slot = out + 16 + 16 * i;
        slot[2] = bt_conn_get_security(conn);
        slot[3] = info.state;
        const bt_addr_le_t *peer = bt_conn_get_dst(conn);
        memcpy(slot + 8, peer->a.val, 6);
        slot[14] = info.id;
        slot[15] = peer->type;
        uint32_t trace = velvet_smp_status(conn, false);
        snapshot->trace[i] = trace & 0xff;
        if (snapshot->detail) sys_put_le32(trace, snapshot->detail + 4 * i);
    }
}

void velvet_split_link_snapshot(uint8_t out[64], uint8_t trace[3], uint8_t *detail) {
    memset(out, 0, 64);
    struct velvet_snapshot snapshot = {out, trace, detail};
    out[0] = 1;
    out[1] = is_enabled;
    out[2] = is_scanning;
    out[3] = MIN(3, ZMK_SPLIT_BLE_PERIPHERAL_COUNT);
    sys_put_le32((uint32_t)atomic_get(&link_scan_error), out + 4);
    sys_put_le32((uint32_t)atomic_get(&link_scan_attempts), out + 8);
    sys_put_le32((uint32_t)atomic_get(&link_connect_error), out + 12);
    for (unsigned i = 0; i < out[3]; i++) {
        uint8_t *slot = out + 16 + 16 * i;
        slot[0] = peripherals[i].state;
        slot[1] = peripherals[i].conn != NULL;
        sys_put_le16(peripherals[i].subscribe_params.value_handle, slot + 4);
        sys_put_le16(peripherals[i].subscribe_params.ccc_handle, slot + 6);
    }
    /* foreach holds live connection references while inspecting security. */
    bt_conn_foreach(BT_CONN_TYPE_LE, link_snapshot_conn, &snapshot);
}
""", "SPLIT_LINK_DIAGNOSTICS")
    replace(path,
            "    int err = bt_le_scan_start(BT_LE_SCAN_PASSIVE, split_central_device_found);",
            """    atomic_inc(&link_scan_attempts); /* LINK_SCAN_RESULT */
    int err = bt_le_scan_start(BT_LE_SCAN_PASSIVE, split_central_device_found);
    atomic_set(&link_scan_error, err);""", "LINK_SCAN_RESULT")
    replace(path,
            "    err = bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN, param, &slot->conn);",
            """    err = bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN, param, &slot->conn);
    atomic_set(&link_connect_error, err); /* LINK_CONNECT_RESULT */""",
            "LINK_CONNECT_RESULT")


def peripheral(app):
    path = Path(app) / "src/split/bluetooth/peripheral.c"
    replace(path, "static bool is_connected = false;", """#include <zephyr/sys/atomic.h>
static atomic_t pad_adv_error, pad_adv_attempts, pad_adv_at;
static bool is_connected = false; /* PAD_ADV_DIAGNOSTICS */""",
            "PAD_ADV_DIAGNOSTICS")
    replace(path, "    const int err = start_advertising(low_duty_advertising);",
            """    const int err = start_advertising(low_duty_advertising);
    atomic_set(&pad_adv_error, err); /* PAD_ADV_RESULT */
    atomic_inc(&pad_adv_attempts);
    atomic_set(&pad_adv_at, k_uptime_get_32());""", "PAD_ADV_RESULT")
    replace(path, "static bool settings_loaded = false;", """static bool settings_loaded = false;
/* PAD_LINK_DIAGNOSTICS: retain original mode RPC prefix, append link state. */
#if IS_ENABLED(CONFIG_PAD_DUAL_IMAGE)
#include <zephyr/sys/byteorder.h>
static void pad_snapshot_bond(const struct bt_bond_info *info, void *data) {
    ARG_UNUSED(info);
    uint8_t *count = data;
    if (*count != UINT8_MAX) (*count)++;
}
static void pad_snapshot_conn(struct bt_conn *conn, void *data) {
    uint8_t *out = data;
    struct bt_conn_info info;
    if (bt_conn_get_info(conn, &info)) return;
    out[6]++;
    out[7] = bt_conn_get_security(conn);
    out[8] = info.state;
    out[9] = info.id;
    const bt_addr_le_t *peer = bt_conn_get_dst(conn);
    out[10] = peer->type;
    memcpy(out + 16, peer->a.val, 6);
}
void pad_split_link_snapshot(uint8_t out[32]) {
    memset(out, 0, 32);
    out[0] = enabled;
    out[1] = settings_loaded;
    out[2] = is_connected;
    out[3] = is_bonded;
    size_t count = 0;
    bt_id_get(NULL, &count);
    out[4] = count;
    if (count > 1) bt_foreach_bond(1, pad_snapshot_bond, out + 5);
    bt_conn_foreach(BT_CONN_TYPE_LE, pad_snapshot_conn, out);
    sys_put_le32((uint32_t)atomic_get(&pad_adv_error), out + 12);
    sys_put_le32((uint32_t)atomic_get(&pad_adv_at), out + 24);
    sys_put_le32((uint32_t)atomic_get(&pad_adv_attempts), out + 28);
}
#endif
""", "PAD_LINK_DIAGNOSTICS")


if __name__ == "__main__":
    {"central": central, "peripheral": peripheral}[sys.argv[1]](sys.argv[2])
