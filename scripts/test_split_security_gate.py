"""Run the patched upstream connection/security callbacks in a host harness."""
from pathlib import Path
import importlib.util
import subprocess
import sys
import tempfile

spec = importlib.util.spec_from_file_location(
    "patch", Path(__file__).with_name("patch_split_security_gate.py"))
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

MOCKS = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#define ARG_UNUSED(x) (void)(x)
#define LOG_DBG(...) ((void)0)
#define LOG_ERR(...) ((void)0)
#define LOG_WRN(...) ((void)0)
#define K_SECONDS(x) ((x)*1000)
#define PERIPHERAL_SLOT_STATE_CONNECTED 2
#define BT_SECURITY_L2 2
#define BT_CONN_TYPE_LE 1
#define BT_GATT_DISCOVER_PRIMARY 1
typedef int atomic_t;
static int atomic_get(const atomic_t *v) { return *v; }
static void atomic_set(atomic_t *v, int n) { *v = n; }
static bool atomic_cas(atomic_t *v, int old, int n) {
    if (*v != old) return false;
    *v = n; return true;
}
static void atomic_inc(atomic_t *v) { (*v)++; }
static void sys_put_le16(uint16_t n, uint8_t *p) {
    p[0] = n; p[1] = n >> 8;
}
static void sys_put_le32(uint32_t n, uint8_t *p) {
    for (unsigned i = 0; i < 4; i++) p[i] = n >> (8 * i);
}
typedef int bt_security_t;
enum bt_security_err { BT_SECURITY_ERR_SUCCESS = 0, BT_SECURITY_ERR_AUTH_FAIL = 5 };
struct bt_conn { int security; };
struct bt_conn_info { int unused; };
struct k_work { int unused; };
struct k_work_delayable { int unused; };
struct discover_params {
    void *uuid;
    void (*func)(void);
    unsigned start_handle, end_handle, type;
};
struct peripheral_slot {
    int state; atomic_t velvet_attempts;
    struct bt_conn *conn;
    struct { unsigned value_handle; } subscribe_params;
    struct discover_params discover_params;
    unsigned selected_physical_layout_handle;
};
static struct bt_conn peer;
static struct peripheral_slot slot, others[2];
static struct bt_conn extra[2];
static int extra_calls[2];
static struct { int uuid; } split_service_uuid;
static struct k_work update_peripherals_selected_layouts_work;
static int security_result, security_calls, discovery_calls, scan_calls;
static int retry_calls, layout_calls;
static struct peripheral_slot *peripheral_slot_for_conn(struct bt_conn *conn) {
    for (int i=0; i<2; i++) if (others[i].conn == conn) return &others[i];
    return slot.conn == conn ? &slot : NULL;
}
static int bt_conn_get_security(struct bt_conn *conn) { return conn->security; }
static int bt_conn_set_security(struct bt_conn *conn, int level) {
    assert(level == BT_SECURITY_L2);
    for (int i=0; i<2; i++) if (conn == &extra[i]) { extra_calls[i]++; return 0; }
    assert(conn == &peer);
    security_calls++;
    return security_result;
}
static int start_scanning(void) { scan_calls++; return 0; }
static void split_central_service_discovery_func(void) {}
static int bt_gatt_discover(struct bt_conn *conn, struct discover_params *params) {
    assert(conn == &peer && conn->security >= BT_SECURITY_L2);
    assert(params->start_handle == 1 && params->end_handle == 0xffff);
    discovery_calls++;
    return 0;
}
static int bt_conn_get_info(struct bt_conn *conn, struct bt_conn_info *info) {
    (void)conn; (void)info; return 0;
}
static void bt_conn_foreach(int type, void (*fn)(struct bt_conn *, void *), void *data) {
    assert(type == BT_CONN_TYPE_LE);
    fn(&peer, data);
    for (int i=0; i<2; i++) if (others[i].conn) fn(others[i].conn, data);
}
static int k_work_submit(struct k_work *work) {
    assert(work == &update_peripherals_selected_layouts_work);
    layout_calls++;
    return 0;
}
static int k_work_schedule(struct k_work_delayable *work, int delay) {
    (void)work;
    assert(delay == 3000);
    retry_calls++;
    return 0;
}
#define K_WORK_DELAYABLE_DEFINE(name, callback) \
    static struct k_work_delayable name; \
    static void (*name##_callback)(struct k_work *) = callback
"""

TESTS = r"""
static void reset(void) {
    memset(&slot, 0, sizeof(slot));
    slot.state = PERIPHERAL_SLOT_STATE_CONNECTED; peer.security = 1; slot.conn = &peer;
    security_result = security_calls = discovery_calls = scan_calls = 0;
    retry_calls = layout_calls = 0;
    velvet_security_request_result = velvet_security_request_count = 0;
    velvet_security_event = 0;
}
int main(void) {
    reset(); split_central_process_connection(&peer);
    assert(security_calls == 1 && discovery_calls == 0 && scan_calls == 0);
    uint8_t debug[8]; velvet_security_snapshot(debug);
    assert(debug[0] == 0 && debug[4] == 1 && debug[7] == 0);
    peer.security = 2;
    split_central_security_changed(&peer, 2, BT_SECURITY_ERR_SUCCESS);
    assert(discovery_calls == 1 && layout_calls == 0 && scan_calls == 1);
    velvet_security_snapshot(debug);
    assert(debug[6] == 0 && debug[7] == 2);
    velvet_security_retry_work_callback(NULL);
    assert(security_calls == 1 && discovery_calls == 1);
    /* Missing callbacks, in-progress SMP and asynchronous failure are bounded. */
    reset(); split_central_process_connection(&peer);
    velvet_security_retry_work_callback(NULL);
    assert(security_calls == 2 && scan_calls == 1);
    split_central_security_changed(&peer, 1, BT_SECURITY_ERR_AUTH_FAIL);
    security_result = -EALREADY;
    for (int i=0; i<10; i++) velvet_security_retry_work_callback(NULL);
    assert(security_calls == 5 && retry_calls == 4 && discovery_calls == 0);
    peer.security = 2;
    split_central_security_changed(&peer, 2, BT_SECURITY_ERR_SUCCESS);
    assert(discovery_calls == 1);
    reset(); split_central_process_connection(&peer);
    slot.state = 1; velvet_security_retry_work_callback(NULL);
    assert(security_calls == 1);
    /* Known bonds at level 2 need no new security request. */
    reset(); peer.security = 2; split_central_process_connection(&peer);
    assert(security_calls == 0 && discovery_calls == 1);
    /* Failed security or an insufficient level must not discover CCCs. */
    reset(); split_central_security_changed(&peer, 2, BT_SECURITY_ERR_AUTH_FAIL);
    split_central_security_changed(&peer, 1, BT_SECURITY_ERR_SUCCESS);
    assert(discovery_calls == 0 && layout_calls == 0);
    /* Temporary resource errors retry without dropping or unpairing the link. */
    const int transient[] = {-ENOMEM, -ENOBUFS, -EBUSY, -EAGAIN};
    for (unsigned i = 0; i < sizeof(transient) / sizeof(transient[0]); i++) {
        reset(); security_result = transient[i]; split_central_process_connection(&peer);
        assert(retry_calls == 1 && discovery_calls == 0);
        velvet_security_snapshot(debug);
        uint32_t error = (uint32_t)debug[0] | (uint32_t)debug[1] << 8 |
                         (uint32_t)debug[2] << 16 | (uint32_t)debug[3] << 24;
        assert((int32_t)error == transient[i] && debug[4] == 1);
        security_result = 0;
        velvet_security_retry_work_callback(NULL);
        assert(security_calls == 2 && slot.conn == &peer);
    }
    /* An authentication policy error must not become an endless retry loop. */
    reset(); security_result = -EINVAL; split_central_process_connection(&peer);
    assert(retry_calls == 0 && discovery_calls == 0 && scan_calls == 1);
    /* A stale delayed callback must ignore a released/reused slot. */
    reset(); slot.conn = NULL; velvet_security_retry_work_callback(NULL);
    split_central_security_changed(&peer, 2, BT_SECURITY_ERR_SUCCESS);
    assert(security_calls == 0 && discovery_calls == 0);
    /* Retain existing layout updates on later security callbacks. */
    reset(); peer.security = 2; slot.subscribe_params.value_handle = 9;
    slot.selected_physical_layout_handle = 10;
    split_central_security_changed(&peer, 2, BT_SECURITY_ERR_SUCCESS);
    assert(discovery_calls == 0 && layout_calls == 1);
    /* A healthy peer and an exhausted peer must not block a third peer. */
    reset(); split_central_process_connection(&peer);
    for (int i=0; i<2; i++) {
        others[i] = slot; others[i].conn = &extra[i];
        extra[i].security = i + 1;
    }
    slot.velvet_attempts = 5;
    velvet_security_retry_work_callback(NULL);
    assert(security_calls == 1 && extra_calls[0] == 1 && extra_calls[1] == 0);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    app = Path(directory)
    central = app / "src/split/bluetooth/central.c"
    central.parent.mkdir(parents=True)
    central.write_text((Path(sys.argv[1]) / "src/split/bluetooth/central.c").read_text())
    module.patch(app)
    patched = central.read_text()
    module.patch(app)
    assert central.read_text() == patched, "Patch is not idempotent"
    functions = []
    for name in ["static void split_central_process_connection(struct bt_conn *conn) {",
                 "static void split_central_security_changed("]:
        start = patched.index(name)
        functions.append(patched[start:module.function_end(patched, start)])
    source = MOCKS + module.RETRY + "\n".join(functions) + TESTS
    test = app / "test.c"
    test.write_text(source)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(test), "-o", str(app / "test")], check=True)
    subprocess.run([str(app / "test")], check=True)
print("Split security: encryption before discovery, callback resume without layout "
      "handle, transient retries, stale callback and existing bond protection passed")
