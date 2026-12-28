"""Isolate Nano key transitions from relay traffic, without a new thread."""
from pathlib import Path
import sys

KEYS = """
static struct k_spinlock nano_lock;
static atomic_t nano_epoch[ZMK_SPLIT_BLE_PERIPHERAL_COUNT];
static void nano_drain(struct k_work *work);
static K_WORK_DEFINE(nano_keys, nano_drain);
static void nano_enqueue(const struct peripheral_event_wrapper *ev) {
    k_spinlock_key_t key = k_spin_lock(&nano_lock);
    nano_push(ev->source, ev->event.data.key_position_event.position,
              ev->event.data.key_position_event.pressed);
    k_spin_unlock(&nano_lock, key);
    k_work_submit(&nano_keys);
}
"""
DRAIN = """
static void nano_drain(struct k_work *work) {
    for (unsigned n = 0; n < 8; n++) {
        struct nano_edge edge;
        k_spinlock_key_t key = k_spin_lock(&nano_lock);
        bool more = nano_pop(&edge);
        k_spin_unlock(&nano_lock, key);
        if (!more) return;
        struct peripheral_event_wrapper ev = {
            .source = edge.source,
            .event = {.type = ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_KEY_POSITION_EVENT,
                      .data = {.key_position_event = {
                          .position = edge.position, .pressed = edge.pressed}}}};
        zmk_split_transport_central_peripheral_event_handler(&bt_central, ev.source, ev.event);
    }
    k_work_submit(work);
}
"""

def patch(app):
    path = Path(app) / 'src/split/bluetooth/central.c'
    text = path.read_text()
    if 'static void nano_drain(' in text:
        return
    def swap(old, new, count=1):
        nonlocal text
        if text.count(old) != count:
            raise ValueError(f'Nano upstream anchor changed: {old}')
        text = text.replace(old, new)

    anchor = 'K_WORK_DEFINE(peripheral_event_work, peripheral_event_work_callback);'
    swap(anchor, anchor + '\n' + Path(__file__).with_name('nano_positions.h').read_text() + KEYS)
    swap('k_msgq_put(&peripheral_event_msgq, &ev, K_NO_WAIT);\n                k_work_submit(&peripheral_event_work);',
         'nano_enqueue(&ev);', 2)
    # Avoid starving input and watchdog work if telemetry keeps arriving.
    swap('while (k_msgq_get(&peripheral_event_msgq, &ev, K_NO_WAIT) == 0) {',
         """for (unsigned n = 0; n < 5; n++) {
        if (k_msgq_get(&peripheral_event_msgq, &ev, K_NO_WAIT)) return;""")
    swap('zmk_split_transport_central_peripheral_event_handler(&bt_central, ev.source, ev.event);\n    }',
         """zmk_split_transport_central_peripheral_event_handler(&bt_central, ev.source, ev.event);
    }
    k_work_submit(work);""")
    text += DRAIN

    # The generic command union includes a 256-byte relay payload that never
    # uses this queue. Reclaim the unused bytes to enlarge the BLE worker stack.
    swap('    struct zmk_split_transport_central_command cmd;', '''
    struct {
        enum zmk_split_transport_central_command_type type;
        union {
            __typeof__(((struct zmk_split_transport_central_command *)0)->data.invoke_behavior) invoke_behavior;
            __typeof__(((struct zmk_split_transport_central_command *)0)->data.set_physical_layout) set_physical_layout;
            __typeof__(((struct zmk_split_transport_central_command *)0)->data.set_hid_indicators) set_hid_indicators;
        } data;
    } cmd;''')
    swap('struct central_cmd_wrapper wrapper = {.source = source, .cmd = cmd};', '''
        struct central_cmd_wrapper wrapper = {.source = source, .cmd.type = cmd.type};
        if (cmd.type == ZMK_SPLIT_TRANSPORT_CENTRAL_CMD_TYPE_INVOKE_BEHAVIOR)
            wrapper.cmd.data.invoke_behavior = cmd.data.invoke_behavior;
        else if (cmd.type == ZMK_SPLIT_TRANSPORT_CENTRAL_CMD_TYPE_SET_PHYSICAL_LAYOUT)
            wrapper.cmd.data.set_physical_layout = cmd.data.set_physical_layout;
        else
            wrapper.cmd.data.set_hid_indicators = cmd.data.set_hid_indicators;''')
    anchor = 'static void update_peripherals_relay_event_work_handler(struct k_work *_work);'
    swap(anchor, 'extern struct k_work_q split_central_split_run_q;\n' + anchor)
    swap('k_work_submit(&update_peripherals_relay_event_work);',
         'k_work_submit_to_queue(&split_central_split_run_q, &update_peripherals_relay_event_work);', 2)

    swap('struct relay_event_wrapper {', 'struct relay_event_wrapper {\n    uint8_t epoch;')
    swap('struct relay_event_wrapper wrapper = {.source = source, .payload = *payload};',
         """struct relay_event_wrapper wrapper = {.source = source, .payload = *payload,
        .epoch = (uint8_t)atomic_get(&nano_epoch[source])};""")
    # Snapshot the handle and retain the connection across all ATT chunks.
    # Disconnect can invalidate the slot while the BLE worker waits for buffers.
    swap('    if (slot->conn != NULL) {\n        bt_conn_unref(slot->conn);\n        slot->conn = NULL;\n    }\n    slot->state = PERIPHERAL_SLOT_STATE_OPEN;', '''
    k_spinlock_key_t key = k_spin_lock(&nano_lock);
    struct bt_conn *old = slot->conn;
    atomic_inc(&nano_epoch[index]);
    slot->conn = NULL;
    slot->state = PERIPHERAL_SLOT_STATE_OPEN;
    k_spin_unlock(&nano_lock, key);
    if (old) bt_conn_unref(old);''')
    a = text.index('split_central_write_relay_event_chunks(struct peripheral_slot *slot,')
    b = text.index('static void update_peripherals_relay_event_work_handler', a)
    send = text[a:b].replace('struct peripheral_slot *slot,','struct bt_conn *conn, uint16_t handle,').replace(
        'slot->relay_event_subscribe_params.value_handle','handle').replace('slot->conn','conn')
    text = text[:a] + send + text[b:]
    a = text.index('        if (slot->state != PERIPHERAL_SLOT_STATE_CONNECTED)', b)
    b = text.index('    if (k_msgq_num_used_get(&relay_event_msgq)', a)
    text = text[:a] + '''        k_spinlock_key_t key = k_spin_lock(&nano_lock);
        uint16_t handle = slot->relay_event_subscribe_params.value_handle;
        struct bt_conn *conn = slot->state == PERIPHERAL_SLOT_STATE_CONNECTED &&
            wrapper.epoch == (uint8_t)atomic_get(&nano_epoch[wrapper.source]) &&\n            slot->conn && handle ? bt_conn_ref(slot->conn) : NULL;
        k_spin_unlock(&nano_lock, key);
        if (conn) {
            if (bt_conn_get_security(conn) >= BT_SECURITY_L2)
                split_central_write_relay_event_chunks(conn, handle, &wrapper.payload);
            bt_conn_unref(conn);
        }
    }

''' + text[b:]
    path.write_text(text)

if __name__ == '__main__':
    patch(sys.argv[1])
