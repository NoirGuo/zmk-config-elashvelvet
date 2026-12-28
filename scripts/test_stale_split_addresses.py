"""Exercise the installed reclamation code with bonded/live/error cases."""
from pathlib import Path
import importlib.util
import subprocess
import tempfile

root = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("patch", root / "patch_stale_split_addresses.py")
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

PREFIX = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#define ZMK_SPLIT_BLE_PERIPHERAL_COUNT 3
#define BT_ID_DEFAULT 0
#define CONFIG_SETTINGS 1
#define IS_ENABLED(x) x
typedef struct { uint8_t type, bytes[6]; } bt_addr_le_t;
static const bt_addr_le_t any;
#define BT_ADDR_LE_ANY (&any)
static bt_addr_le_t peripheral_addrs[3];
struct bt_bond_info { bt_addr_le_t addr; };
static bool bonded[3];
static int delete_error, deleted, selected;
static bool bt_addr_le_eq(const bt_addr_le_t *a, const bt_addr_le_t *b) {
    return memcmp(a, b, sizeof(*a)) == 0;
}
static void bt_addr_le_copy(bt_addr_le_t *a, const bt_addr_le_t *b) { *a = *b; }
static void bt_foreach_bond(unsigned id, void (*fn)(const struct bt_bond_info *, void *),
                            void *data) {
    assert(id == 0);
    for (unsigned i = 0; i < 3; i++) {
        if (bonded[i]) {
            struct bt_bond_info info = {.addr = peripheral_addrs[i]};
            fn(&info, data);
        }
    }
}
static int settings_delete(const char *key) {
    char expected[40];
    snprintf(expected, sizeof(expected), "ble/peripheral_addresses/%d", selected);
    assert(!strcmp(key, expected));
    deleted++;
    return delete_error;
}
#define PERIPHERAL_SLOT_STATE_OPEN 0
static struct { unsigned state; void *conn; } peripherals[3];
static int zmk_ble_put_peripheral_addr(const bt_addr_le_t *addr) {
    for (int i = 0; i < 3; i++)
        if (bt_addr_le_eq(addr, &peripheral_addrs[i])) return i;
    for (int i = 0; i < 3; i++) {
        if (bt_addr_le_eq(BT_ADDR_LE_ANY, &peripheral_addrs[i])) {
            peripheral_addrs[i] = *addr;
            return i;
        }
    }
    return -ENOMEM;
}
"""

TESTS = r"""
static void reset(void) {
    memset(peripherals, 0, sizeof(peripherals));
    memset(bonded, 0, sizeof(bonded));
    for (unsigned i = 0; i < 3; i++)
        peripheral_addrs[i] = (bt_addr_le_t){.type = 1, .bytes = {i + 1}};
    deleted = delete_error = selected = 0;
}
static void test_host(void);
int main(void) {
    test_host();
    const bt_addr_le_t newcomer = {.type = 1, .bytes = {99}};
    reset(); bonded[0] = true; bonded[1] = true; selected = 2;
    assert(try_reserve(&newcomer) == 2 && deleted == 1);
    assert(peripheral_addrs[0].bytes[0] == 1 && peripheral_addrs[1].bytes[0] == 2);
    reset(); bonded[0] = bonded[1] = bonded[2] = true;
    assert(try_reserve(&newcomer) == -ENOMEM && deleted == 0);
    reset(); peripherals[0].state = 1; peripherals[1].conn = (void *)1; selected = 2;
    assert(try_reserve(&newcomer) == 2 && deleted == 1);
    reset(); bonded[1] = bonded[2] = true; delete_error = -EIO;
    assert(try_reserve(&newcomer) == -ENOMEM && peripheral_addrs[0].bytes[0] == 1);
    reset(); bonded[1] = bonded[2] = true; delete_error = -ENOENT;
    assert(try_reserve(&newcomer) == 0);
    reset();
    assert(try_reserve(&peripheral_addrs[1]) == 1 && deleted == 0);
    reset(); peripheral_addrs[0] = any;
    assert(try_reserve(&newcomer) == 0 && deleted == 0);
    assert(velvet_reclaim_unbonded_split_address(3) == -EINVAL);
    return 0;
}
"""

HOST_TESTS = r"""
static int reserve_peripheral_slot(const bt_addr_le_t *addr) {
    return zmk_ble_put_peripheral_addr(addr);
}
static int host_found(const bt_addr_le_t *addr, bool matched_uuid) {
    int slot_idx = reserve_peripheral_slot(addr);
""" + module.HOST_RETRY + r"""
    return slot_idx;
}
static void test_host(void) {
    const bt_addr_le_t fresh = {.type = 1, .bytes = {42}};
    reset();
    assert(host_found(&fresh, false) == -ENOMEM && !deleted);
    bonded[0] = true;
    assert(host_found(&fresh, true) == -ENOMEM && !deleted);
    bonded[0] = false; peripherals[0].state = 1;
    assert(host_found(&fresh, true) == -ENOMEM && !deleted);
    peripherals[0].state = 0; peripherals[0].conn = (void *)1;
    assert(host_found(&fresh, true) == -ENOMEM && !deleted);
    peripherals[0].conn = NULL; delete_error = -EIO;
    assert(host_found(&fresh, true) == -ENOMEM && peripheral_addrs[0].bytes[0] == 1);
    delete_error = 0; deleted = 0;
    assert(host_found(&fresh, true) == 0 && deleted == 1);
    assert(host_found(&fresh, true) == 0 && deleted == 1);
    reset();
    assert(host_found(&fresh, true) == -ENOMEM && !deleted);
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    source = PREFIX + module.BLE_HELPER + """
static int try_reserve(const bt_addr_le_t *addr) {
    int i = zmk_ble_put_peripheral_addr(addr);
""" + module.CENTRAL_RETRY + "\n    return i;\n}\n" + TESTS + HOST_TESTS
    (path / "test.c").write_text(source)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path / "test.c"), "-o", str(path / "test")], check=True)
    subprocess.run([str(path / "test")], check=True)
print("Stale split slots: preserve bonded/live peers; reclaim only idle unbonded "
      "addresses; preserve table on deletion error; known/open slots unchanged")
