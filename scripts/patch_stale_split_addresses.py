"""Reclaim failed, unbonded split candidates only when the address table is full."""
from pathlib import Path
import argparse

BLE_HELPER = r"""
/* VELVET_STALE_SPLIT_ADDRESS: never unpair, and never evict a bonded peer. */
struct velvet_split_bond_lookup {
    const bt_addr_le_t *address;
    bool bonded;
};
static void velvet_find_split_bond(const struct bt_bond_info *info, void *data) {
    struct velvet_split_bond_lookup *lookup = data;
    if (bt_addr_le_eq(&info->addr, lookup->address)) lookup->bonded = true;
}
int velvet_reclaim_unbonded_split_address(unsigned index) {
    if (index >= ZMK_SPLIT_BLE_PERIPHERAL_COUNT) return -EINVAL;
    if (bt_addr_le_eq(&peripheral_addrs[index], BT_ADDR_LE_ANY)) return 0;
    struct velvet_split_bond_lookup lookup = {
        .address = &peripheral_addrs[index],
    };
    bt_foreach_bond(BT_ID_DEFAULT, velvet_find_split_bond, &lookup);
    if (lookup.bonded) return -EACCES;
#if IS_ENABLED(CONFIG_SETTINGS)
    char key[40];
    snprintf(key, sizeof(key), "ble/peripheral_addresses/%u", index);
    int err = settings_delete(key);
    if (err && err != -ENOENT) return err;
#endif
    bt_addr_le_copy(&peripheral_addrs[index], BT_ADDR_LE_ANY);
    return 1;
}
"""

CENTRAL_RETRY = r"""
    /* VELVET_RECLAIM_OPEN_SLOT: an address saved before a failed connection
     * must not permanently consume all peripheral slots. */
    if (i < 0) {
        extern int velvet_reclaim_unbonded_split_address(unsigned index);
        for (unsigned old = 0; old < ZMK_SPLIT_BLE_PERIPHERAL_COUNT; old++) {
            if (peripherals[old].state != PERIPHERAL_SLOT_STATE_OPEN ||
                peripherals[old].conn != NULL) continue;
            if (velvet_reclaim_unbonded_split_address(old) > 0) {
                i = zmk_ble_put_peripheral_addr(addr);
                if (i >= 0) break;
            }
        }
    }
"""


def install(path, anchor, addition, marker, before=False):
    text = path.read_text()
    if marker in text:
        return
    if text.count(anchor) != 1:
        raise ValueError(f"Expected one stale-address anchor: {path}: {anchor!r}")
    replacement = addition + anchor if before else anchor + addition
    path.write_text(text.replace(anchor, replacement, 1))


HOST_RETRY = r"""
    /* VELVET_HOST_RECLAIM: directed advertisements have no discovery UUID.
     * Limit automatic replacement to one per boot to avoid flash churn if
     * multiple unpaired halves are in range and pairing keeps failing. */
    static bool reclaimed;
    if (matched_uuid && slot_idx == -ENOMEM && !reclaimed &&
        peripherals[0].state == PERIPHERAL_SLOT_STATE_OPEN && !peripherals[0].conn) {
        extern int velvet_reclaim_unbonded_split_address(unsigned index);
        if (velvet_reclaim_unbonded_split_address(0) > 0) {
            reclaimed = true;
            slot_idx = reserve_peripheral_slot(addr);
        }
    }
"""


def patch_host(central):
    text = central.read_text()
    if "VELVET_HOST_RECLAIM" in text:
        return
    if "VELVET_HOST_DISCOVERY" not in text or "VELVET_RECLAIM_OPEN_SLOT" in text:
        raise ValueError("Apply to the Velvet host after patch_zmk.py only")
    # Distinguish the UUID parser from the direct-advertising fast path.
    for old, new in (
        ("split_central_eir_found(const bt_addr_le_t *addr) {",
         "split_central_eir_found(const bt_addr_le_t *addr, bool matched_uuid) {"),
        ("return split_central_eir_found(addr);", "return split_central_eir_found(addr, true);"),
        ("        split_central_eir_found(addr);", "        split_central_eir_found(addr, false);"),
    ):
        if text.count(old) != 1:
            raise ValueError(f"Expected one Velvet discovery anchor: {old!r}")
        text = text.replace(old, new)
    central.write_text(text)
    install(central, "    int slot_idx = reserve_peripheral_slot(addr);",
            HOST_RETRY, "VELVET_HOST_RECLAIM")


def patch(app, velvet_host=False):
    app = Path(app)
    install(app / "src/ble.c",
            "int zmk_ble_put_peripheral_addr(const bt_addr_le_t *addr) {",
            BLE_HELPER, "VELVET_STALE_SPLIT_ADDRESS", before=True)
    central = app / "src/split/bluetooth/central.c"
    if velvet_host:
        patch_host(central)
        return
    install(central,
            "    int i = zmk_ble_put_peripheral_addr(addr);",
            CENTRAL_RETRY, "VELVET_RECLAIM_OPEN_SLOT")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("app")
    parser.add_argument("--velvet-host", action="store_true")
    args = parser.parse_args()
    patch(args.app, args.velvet_host)
