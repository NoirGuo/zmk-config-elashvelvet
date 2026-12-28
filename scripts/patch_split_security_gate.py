"""Complete split encryption before GATT discovery; retain existing bonds."""
from pathlib import Path
import sys

RETRY = r"""
/* VELVET_SPLIT_SECURITY_GATE: bounded L2 retries per live split connection. */
static atomic_t velvet_security_request_result, velvet_security_request_count;
static atomic_t velvet_security_event;
void velvet_security_snapshot(uint8_t out[8]) {
    sys_put_le32((uint32_t)atomic_get(&velvet_security_request_result), out);
    sys_put_le16((uint16_t)atomic_get(&velvet_security_request_count), out + 4);
    unsigned event = atomic_get(&velvet_security_event);
    out[6] = event & 0xff;
    out[7] = event >> 8;
}
static void velvet_request_l2(struct bt_conn *conn, struct peripheral_slot *slot);
static void velvet_security_retry_conn(struct bt_conn *conn, void *data) {
    ARG_UNUSED(data);
    struct peripheral_slot *slot = peripheral_slot_for_conn(conn);
    if (slot && slot->state == PERIPHERAL_SLOT_STATE_CONNECTED &&
        atomic_get(&slot->velvet_attempts) > 0 && bt_conn_get_security(conn) < BT_SECURITY_L2)
        velvet_request_l2(conn, slot);
}
static void velvet_security_retry(struct k_work *work) {
    ARG_UNUSED(work);
    bt_conn_foreach(BT_CONN_TYPE_LE, velvet_security_retry_conn, NULL);
    /* A silent peer must never keep the other halves out indefinitely. */
    start_scanning();
}
K_WORK_DELAYABLE_DEFINE(velvet_security_retry_work, velvet_security_retry);
/* A successful return only starts SMP. Check again even if no callback arrives.
 * Share one timer across all peers, without postponing an earlier check. */
static void velvet_request_l2(struct bt_conn *conn, struct peripheral_slot *slot) {
    int n = atomic_get(&slot->velvet_attempts);
    if (n >= 5 || !atomic_cas(&slot->velvet_attempts, n, n + 1)) return;
    if (slot->conn != conn || bt_conn_get_security(conn) >= BT_SECURITY_L2) return;
    int err = bt_conn_set_security(conn, BT_SECURITY_L2);
    atomic_set(&velvet_security_request_result, err);
    atomic_inc(&velvet_security_request_count);
    if (err && err != -EALREADY && err != -ENOMEM && err != -ENOBUFS &&
        err != -EBUSY && err != -EAGAIN) {
        atomic_set(&slot->velvet_attempts, 5);
        return;
    }
    if (n < 4) k_work_schedule(&velvet_security_retry_work, K_SECONDS(3));
}
"""

GATE = r"""
    if (bt_conn_get_security(conn) < BT_SECURITY_L2) {
        velvet_request_l2(conn, slot);
        /* Resume on L2 or the shared retry timer. A permanent synchronous
         * error has no pending timer, so release scanning immediately. */
        if (atomic_get(&slot->velvet_attempts) >= 5) start_scanning();
        return;
    }
"""

CALLBACK = r"""static void split_central_security_changed(struct bt_conn *conn, bt_security_t level,
                                           enum bt_security_err err) {
    struct peripheral_slot *slot = peripheral_slot_for_conn(conn);
    if (!slot) return;
    atomic_set(&velvet_security_event, ((unsigned)level << 8) | (unsigned)err);
    if (err || level < BT_SECURITY_L2) return;

    atomic_set(&slot->velvet_attempts, 0);
    /* VELVET_SECURITY_RESUME: discovery has not run yet, so the selected-layout
     * handle is normally zero here. Do not use it as a readiness prerequisite. */
    split_central_process_connection(conn);
    if (slot->selected_physical_layout_handle)
        k_work_submit(&update_peripherals_selected_layouts_work);
}
"""


def function_end(text, start):
    begin = text.index("{", start)
    depth = 1
    for i in range(begin + 1, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if not depth:
                return i + 1
    raise ValueError("Unbalanced function")


def patch(app):
    path = Path(app) / "src/split/bluetooth/central.c"
    text = path.read_text()
    if "VELVET_SPLIT_SECURITY_GATE" in text:
        if "VELVET_SECURITY_RESUME" not in text:
            raise ValueError("Incomplete security patch")
        return
    for marker, extra in [
        ("struct peripheral_slot {", "\n    atomic_t velvet_attempts;"),
        ("peripherals[idx].state = PERIPHERAL_SLOT_STATE_CONNECTED;",
         "\n    atomic_set(&peripherals[idx].velvet_attempts, 0);"),
    ]:
        if text.count(marker) != 1:
            raise ValueError(f"Unexpected split slot definition: {marker}")
        text = text.replace(marker, marker + extra)
    anchor = "static void split_central_process_connection(struct bt_conn *conn) {"
    if text.count(anchor) != 1:
        raise ValueError("Unexpected connection processing function")
    start = text.index(anchor)
    end = function_end(text, start)
    body = text[start:end]
    gate = "    if (!slot->subscribe_params.value_handle) {"
    if body.count(gate) != 1:
        raise ValueError("Unexpected discovery gate")
    text = text[:start] + RETRY + body.replace(gate, GATE + gate, 1) + text[end:]
    start = text.index("static void split_central_security_changed(")
    end = function_end(text, start)
    text = text[:start] + CALLBACK + text[end:]
    path.write_text(text)


if __name__ == "__main__":
    patch(sys.argv[1])
