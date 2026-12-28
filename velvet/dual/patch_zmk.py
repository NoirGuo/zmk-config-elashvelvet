"""Velvet-only hooks, separate from the proven Pad source patches."""
from pathlib import Path
import sys


def replace(path, old, new, marker):
    source = path.read_text()
    if marker in source:
        return
    if source.count(old) != 1:
        raise ValueError(f"Expected one Velvet hook anchor: {path}: {old!r}")
    path.write_text(source.replace(old, new, 1))


def patch(app):
    app = Path(app)
    replace(app / "src/main.c", "    settings_load();\n#endif", """    settings_load();
#endif
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT) || (IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) && CONFIG_VELVET_DUAL_SLOT == 1)
    extern void velvet_link_start(void);
    velvet_link_start();
#endif /* VELVET_LINK_START */""", "VELVET_LINK_START")
    # Unplugging after hours on USB must start a new timeout. Otherwise a hub
    # restart sends the keyboard into deep sleep at once.
    replace(app / "src/activity.c", """    if (activity_settings.sleep_ms > 0 && inactive_time > activity_settings.sleep_ms &&
        !is_usb_power_present()) {""", """#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT) || IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT)
    static int32_t velvet_usb_seen;
    if (is_usb_power_present()) velvet_usb_seen = current;
    int32_t velvet_unplugged_ms = current - velvet_usb_seen;
#else
    int32_t velvet_unplugged_ms = INT32_MAX;
#endif /* VELVET_USB_GRACE */
    if (activity_settings.sleep_ms > 0 && inactive_time > activity_settings.sleep_ms &&
        velvet_unplugged_ms > activity_settings.sleep_ms && !is_usb_power_present()) {""", "VELVET_USB_GRACE")
    replace(app / "src/activity.c", "        sys_poweroff();", """
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT) || IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT)
        extern void velvet_arm_matrix_wake(void);
        (void)irq_lock();
        velvet_arm_matrix_wake();
#endif /* VELVET_WAKE_ARM */
        sys_poweroff();""", "VELVET_WAKE_ARM")
    replace(app / "src/activity.c", "            zmk_pm_resume_devices();", """            zmk_pm_resume_devices();
            /* VELVET_WAKE_ABORT: a failed suspend already notified ESB of sleep. */
            (void)note_activity();""", "VELVET_WAKE_ABORT")
    anchor = "        bool pressed = (ev.state == ZMK_KSCAN_EVENT_STATE_PRESSED);"
    replace(app / "src/physical_layouts.c", anchor, anchor + """
#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT)
        extern bool velvet_dual_matrix_event(uint32_t row, uint32_t col, bool pressed);
        if (velvet_dual_matrix_event(ev.row, ev.column, pressed)) continue;
#endif
""", "velvet_dual_matrix_event")
    # Pure BLE Split hooks for the standalone right host (0b49591).
    uuid = ", ".join(f"0x{x:02x}" for x in
                    [0x8a, 0x61, 0x47, 0xb0, 0x24, 0x99, 0x4f, 0x82,
                     0x9a, 0xe1, 0x5b, 0xc7, 0x11, 0x6e, 0x40, 0x02])
    central = app / "src/split/bluetooth/central.c"
    if central.exists():
        source = central.read_text()
        if "VELVET_HOST_DISCOVERY" not in source:
            start = source.index("static bool split_central_eir_parse")
            end = source.index("static void split_central_device_found", start)
            parser = source[start:end].replace("ZMK_SPLIT_BT_SERVICE_UUID", "VELVET_DISCOVERY_UUID")
            if "{" in parser:
                parser = parser.replace("{", "{\n#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) && CONFIG_VELVET_DUAL_SLOT == 1 && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)\n    extern void velvet_central_eir_seen(void);\n    velvet_central_eir_seen();\n#endif", 1)
            parser = parser.replace(
                "return split_central_eir_found(addr);",
                "{\n#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) && CONFIG_VELVET_DUAL_SLOT == 1 && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)\n                extern void velvet_central_uuid_hit(void);\n                velvet_central_uuid_hit();\n#endif\n                return split_central_eir_found(addr);\n            }",
                1,
            )
            source = source[:start] + """
#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) && CONFIG_VELVET_DUAL_SLOT == 1 && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
#define VELVET_DISCOVERY_UUID """ + uuid + """
#else
#define VELVET_DISCOVERY_UUID ZMK_SPLIT_BT_SERVICE_UUID
#endif /* VELVET_HOST_DISCOVERY */
""" + parser + source[end:]
            central.write_text(source)
        msg = '        LOG_ERR("Scanning failed to start (err %d)", err);'
        replace(central, msg, """
#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) && CONFIG_VELVET_DUAL_SLOT == 1 && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
        is_scanning = false; /* VELVET_SCAN_ROLLBACK */
#endif
""" + msg, "VELVET_SCAN_ROLLBACK")
        c_anchor = "static void notify_transport_status(void) {"
        replace(central, "    int slot_idx = reserve_peripheral_slot(addr);", """    int slot_idx = reserve_peripheral_slot(addr);
#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) && CONFIG_VELVET_DUAL_SLOT == 1 && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
    extern void velvet_central_slot_rc(int rc);
    velvet_central_slot_rc(slot_idx);
#endif /* VELVET_SLOT_RC */""", "VELVET_SLOT_RC")
        replace(central, "    // Stop scanning so we can connect to the peripheral device.\n    int err = stop_scanning();", """    // Stop scanning so we can connect to the peripheral device.
    int err = stop_scanning();
#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) && CONFIG_VELVET_DUAL_SLOT == 1 && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
    extern void velvet_central_stop_rc(int rc);
    velvet_central_stop_rc(err);
#endif /* VELVET_STOP_RC */""", "VELVET_STOP_RC")
        replace(central, "    err = bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN, param, &slot->conn);", """    err = bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN, param, &slot->conn);
#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) && CONFIG_VELVET_DUAL_SLOT == 1 && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
    extern void velvet_central_create_rc(int rc);
    velvet_central_create_rc(err);
#endif /* VELVET_CREATE_RC */""", "VELVET_CREATE_RC")
        replace(central, c_anchor, """
#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) && CONFIG_VELVET_DUAL_SLOT == 1 && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
int velvet_host_transport_start(void);
int velvet_host_transport_start(void) {
    extern const struct zmk_split_transport_central *active_transport;
    if (IS_ENABLED(CONFIG_ZMK_BLE_CLEAR_BONDS_ON_START)) return -EPERM;
    if (active_transport && active_transport != &bt_central) return -EBUSY;
    active_transport = &bt_central;
    return split_central_bt_set_enabled(true);
}
void velvet_host_link_status(uint8_t *out);
void velvet_host_link_status(uint8_t *out) {
    out[0] = is_enabled;
    out[1] = is_scanning;
    out[2] = peripherals[0].state;
    out[3] = peripherals[0].subscribe_params.value_handle != 0;
}
int velvet_host_clear_split_bond(void);
int velvet_host_clear_split_bond(void) {
    int err = bt_unpair(BT_ID_DEFAULT, NULL);
    if (!peripherals[0].conn) {
        release_peripheral_slot(0);
    }
    (void)split_central_bt_set_enabled(false);
    int scan_err = split_central_bt_set_enabled(true);
    return err ? err : scan_err;
}
#include <zephyr/sys/atomic.h>
static atomic_t velvet_c_eir_calls;
static atomic_t velvet_c_uuid_hits;
static atomic_t velvet_c_slot_rc = ATOMIC_INIT(99);
static atomic_t velvet_c_stop_rc = ATOMIC_INIT(99);
static atomic_t velvet_c_create_rc = ATOMIC_INIT(99);
void velvet_central_eir_seen(void);
void velvet_central_eir_seen(void) { atomic_inc(&velvet_c_eir_calls); }
void velvet_central_uuid_hit(void);
void velvet_central_uuid_hit(void) { atomic_inc(&velvet_c_uuid_hits); }
void velvet_central_slot_rc(int rc);
void velvet_central_slot_rc(int rc) { atomic_set(&velvet_c_slot_rc, (atomic_val_t)rc); }
void velvet_central_stop_rc(int rc);
void velvet_central_stop_rc(int rc) { atomic_set(&velvet_c_stop_rc, (atomic_val_t)rc); }
void velvet_central_create_rc(int rc);
void velvet_central_create_rc(int rc) { atomic_set(&velvet_c_create_rc, (atomic_val_t)rc); }
static void velvet_count_bond(const struct bt_bond_info *info, void *user) {
    ARG_UNUSED(info);
    (*(uint8_t *)user)++;
}
void velvet_host_central_diag(uint8_t out[16]);
void velvet_host_central_diag(uint8_t out[16]) {
    uint32_t eir = (uint32_t)atomic_get(&velvet_c_eir_calls);
    int16_t slot_rc = (int16_t)atomic_get(&velvet_c_slot_rc);
    int16_t stop_rc = (int16_t)atomic_get(&velvet_c_stop_rc);
    int16_t create_rc = (int16_t)atomic_get(&velvet_c_create_rc);
    uint8_t bonds = 0;
    bt_foreach_bond(BT_ID_DEFAULT, velvet_count_bond, &bonds);
    memset(out, 0, 16);
    memcpy(out, &eir, 4);
    out[4] = bonds;
    out[5] = is_enabled ? 1u : 0u;
    out[6] = is_scanning ? 1u : 0u;
    out[7] = (uint8_t)peripherals[0].state;
    out[8] = peripherals[0].conn ? 1u : 0u;
    out[9] = (uint8_t)atomic_get(&velvet_c_uuid_hits);
    memcpy(out + 10, &slot_rc, 2);
    memcpy(out + 12, &stop_rc, 2);
    memcpy(out + 14, &create_rc, 2);
}
#endif

""" + c_anchor, "int velvet_host_transport_start(void)")
    peripheral = app / "src/split/bluetooth/peripheral.c"
    if peripheral.exists():
        replace(peripheral, "static bool is_connected = false;", """
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT) && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
#include <zephyr/sys/atomic.h>
static atomic_t velvet_identity;
static atomic_t velvet_adv_err;
static atomic_t velvet_adv_calls;
static atomic_t velvet_adv_bonded;
uint8_t velvet_left_identity(void) { return (uint8_t)atomic_get(&velvet_identity); }
static const struct bt_data velvet_host_ad[] = {
    BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
    BT_DATA_BYTES(BT_DATA_UUID128_ALL, """ + uuid + """),
};
#endif
static bool is_connected = false;""", "static atomic_t velvet_identity;")
        replace(peripheral, "    bt_foreach_bond(BT_ID_DEFAULT, each_bond, &central_addr);", """
    uint8_t identity = BT_ID_DEFAULT;
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT) && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
    identity = velvet_left_identity();
#endif
    bt_foreach_bond(identity, each_bond, &central_addr);""", "identity = velvet_left_identity();")
        replace(peripheral, "        return bt_le_adv_start(&adv_param, NULL, 0, NULL, 0);", """
        adv_param.id = identity; /* VELVET_DIRECTED_ID */
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT) && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
        atomic_set(&velvet_adv_bonded, 1);
        atomic_inc(&velvet_adv_calls);
        {
            int velvet_rc = bt_le_adv_start(&adv_param, NULL, 0, NULL, 0);
            atomic_set(&velvet_adv_err, velvet_rc);
            return velvet_rc;
        }
#else
        return bt_le_adv_start(&adv_param, NULL, 0, NULL, 0);
#endif""", "VELVET_DIRECTED_ID")
        replace(peripheral, "        return bt_le_adv_start(BT_LE_ADV_CONN_FAST_2, zmk_ble_ad, ARRAY_SIZE(zmk_ble_ad), NULL, 0);", """
        struct bt_le_adv_param param = *BT_LE_ADV_CONN_FAST_2;
        param.id = identity; /* VELVET_UNBONDED_ID */
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT) && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
        atomic_set(&velvet_adv_bonded, 0);
        atomic_inc(&velvet_adv_calls);
        {
            int velvet_rc = (identity != BT_ID_DEFAULT)
                ? bt_le_adv_start(&param, velvet_host_ad, ARRAY_SIZE(velvet_host_ad), NULL, 0)
                : bt_le_adv_start(&param, zmk_ble_ad, ARRAY_SIZE(zmk_ble_ad), NULL, 0);
            atomic_set(&velvet_adv_err, velvet_rc);
            return velvet_rc;
        }
#endif
        return bt_le_adv_start(&param, zmk_ble_ad, ARRAY_SIZE(zmk_ble_ad), NULL, 0);""", "VELVET_UNBONDED_ID")
        replace(peripheral, "K_WORK_DEFINE(advertising_work, advertising_cb);", """K_WORK_DEFINE(advertising_work, advertising_cb);
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT) && IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
void velvet_left_adv_diag(uint8_t *out_en, uint8_t *out_bonded, uint8_t *out_calls, int *out_err);
void velvet_left_adv_diag(uint8_t *out_en, uint8_t *out_bonded, uint8_t *out_calls, int *out_err) {
    *out_en = enabled ? 1u : 0u;
    *out_bonded = (uint8_t)atomic_get(&velvet_adv_bonded);
    *out_calls = (uint8_t)atomic_get(&velvet_adv_calls);
    *out_err = (int)atomic_get(&velvet_adv_err);
}
static void velvet_disconnect(struct bt_conn *conn, void *user_data) {
    int *error = user_data;
    struct bt_conn_info info;
    if (!bt_conn_get_info(conn, &info) && info.role == BT_CONN_ROLE_PERIPHERAL) {
        int rc = bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
        if (!rc) *error = 0;
        else if (*error != 0) *error = rc;
    }
}
int velvet_left_select_identity(uint8_t identity) {
    uint8_t old = velvet_left_identity();
    if (old == identity) return 0;
    k_work_cancel(&advertising_work);
    int err = bt_le_adv_stop();
    if (err && err != -EALREADY) return err;
    atomic_set(&velvet_identity, identity);
    int disconnect_error = -ENOTCONN;
    bt_conn_foreach(BT_CONN_TYPE_LE, velvet_disconnect, &disconnect_error);
    if (disconnect_error != 0 && disconnect_error != -ENOTCONN) {
        atomic_set(&velvet_identity, old);
        if (enabled) k_work_submit(&advertising_work);
        return disconnect_error;
    }
    if (disconnect_error == -ENOTCONN && enabled) {
        low_duty_advertising = false;
        k_work_submit(&advertising_work);
    }
    return 0;
}
#endif""", "int velvet_left_select_identity(")


if __name__ == "__main__":
    patch(sys.argv[1])
