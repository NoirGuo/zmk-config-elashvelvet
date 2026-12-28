"""Pad-only local switching and peripheral position offset hooks."""
from pathlib import Path
import sys

def replace(path, old, new, marker):
    text = path.read_text()
    if marker in text: return
    if text.count(old) != 1: raise ValueError(f'Unexpected ZMK anchor: {path}: {old}')
    path.write_text(text.replace(old, new, 1))

def patch(app):
    app = Path(app)
    anchor = '        bool pressed = (ev.state == ZMK_KSCAN_EVENT_STATE_PRESSED);'
    replace(app / 'src/physical_layouts.c', anchor, anchor + '''
#if IS_ENABLED(CONFIG_PAD_DUAL_IMAGE)
        extern bool pad_dual_matrix_event(uint32_t row, uint32_t col, bool pressed);
        if (pad_dual_matrix_event(ev.row, ev.column, pressed)) continue;
#endif
''', 'pad_dual_matrix_event')
    replace(app / 'src/split/peripheral.c', '.position = pos_ev->position,', '''.position = pos_ev->position
#if IS_ENABLED(CONFIG_PAD_DUAL_IMAGE)
                             + CONFIG_PAD_DUAL_RECEIVER_OFFSET
#endif
                             ,''', 'CONFIG_PAD_DUAL_RECEIVER_OFFSET')
    replace(app / 'src/split/bluetooth/service.c',
            'static uint8_t num_of_positions = ZMK_KEYMAP_LEN;', '''#if IS_ENABLED(CONFIG_PAD_DUAL_IMAGE)
BUILD_ASSERT(ZMK_KEYMAP_LEN + CONFIG_PAD_DUAL_RECEIVER_OFFSET <= POS_STATE_LEN * 8);
static uint8_t num_of_positions = ZMK_KEYMAP_LEN + CONFIG_PAD_DUAL_RECEIVER_OFFSET;
#else
static uint8_t num_of_positions = ZMK_KEYMAP_LEN;
#endif''', 'CONFIG_PAD_DUAL_RECEIVER_OFFSET')
    replace(app / 'src/split/bluetooth/peripheral.c',
            '    bt_foreach_bond(BT_ID_DEFAULT, each_bond, &central_addr);',
            """    uint8_t pad_identity = BT_ID_DEFAULT;
#if IS_ENABLED(CONFIG_PAD_DUAL_IMAGE)
    /* Identity 1 has a generated static address, distinct from standalone ID 0. */
    size_t identities = 0;
    bt_id_get(NULL, &identities);
    if (identities < 2) {
        int created = bt_id_create(NULL, NULL);
        if (created < 0) return created;
        bt_id_get(NULL, &identities);
        if (identities < 2) return -ENOMEM;
    }
    pad_identity = 1;
#endif
    bt_foreach_bond(pad_identity, each_bond, &central_addr);""", 'pad_identity')
    replace(app / 'src/split/bluetooth/peripheral.c',
            '        return bt_le_adv_start(&adv_param, NULL, 0, NULL, 0);',
            '        adv_param.id = pad_identity; /* PAD_DUAL_ADV_ID */\n'
            '        return bt_le_adv_start(&adv_param, NULL, 0, NULL, 0);', 'PAD_DUAL_ADV_ID')
    replace(app / 'src/split/bluetooth/peripheral.c',
            '        return bt_le_adv_start(BT_LE_ADV_CONN_FAST_2, zmk_ble_ad, ARRAY_SIZE(zmk_ble_ad), NULL, 0);',
            '        struct bt_le_adv_param param = *BT_LE_ADV_CONN_FAST_2;\n'
            '        param.id = pad_identity; /* PAD_DUAL_UNBONDED_ID */\n'
            '        return bt_le_adv_start(&param, zmk_ble_ad, ARRAY_SIZE(zmk_ble_ad), NULL, 0);',
            'PAD_DUAL_UNBONDED_ID')
    replace(app / 'src/studio/CMakeLists.txt',
            'target_sources(app PRIVATE keymap_subsystem.c)',
            'if(NOT CONFIG_PAD_DUAL_IMAGE OR NOT CONFIG_ZMK_SPLIT OR CONFIG_ZMK_SPLIT_ROLE_CENTRAL)\n'
            '  target_sources(app PRIVATE keymap_subsystem.c)\n'
            'endif() # PAD_DUAL_PERIPHERAL_RPC\n', 'PAD_DUAL_PERIPHERAL_RPC')
    # A split peripheral has no host HID endpoints. Keep Studio on USB CDC.
    only_host = '!IS_ENABLED(CONFIG_PAD_DUAL_IMAGE_SLOT)'
    rpc = app / 'src/studio/rpc.c'
    selected = '    enum zmk_transport transport = zmk_endpoint_get_selected().transport;'
    replace(rpc, selected, '#if ' + only_host + '\n' + selected +
            '\n#else\n    enum zmk_transport transport = ZMK_TRANSPORT_USB;\n#endif', 'enum zmk_transport transport = ZMK_TRANSPORT_USB;')
    begin = '    struct zmk_endpoint_changed *ep_changed = as_zmk_endpoint_changed(eh);'
    end = '    struct zmk_studio_rpc_notification *rpc_notify ='
    replace(rpc, begin, '#if ' + only_host + ' /* PAD_HOST_LISTENER */\n' + begin, 'PAD_HOST_LISTENER')
    replace(rpc, end, '#endif /* PAD_HOST_LISTENER_END */\n' + end, 'PAD_HOST_LISTENER_END')
    sub = 'ZMK_SUBSCRIPTION(studio_rpc, zmk_endpoint_changed);'
    replace(rpc, sub, '#if ' + only_host + '\n' + sub + '\n#endif /* PAD_HOST_SUB */', 'PAD_HOST_SUB')
    hid = 'target_sources_ifdef(CONFIG_ZMK_USB app PRIVATE src/usb_hid.c)'
    replace(app / 'CMakeLists.txt', hid, 'if(NOT CONFIG_PAD_DUAL_IMAGE_SLOT)\n' + hid +
            '\nendif() # PAD_HOST_HID', 'PAD_HOST_HID')
    import shutil
    shutil.copytree(Path(__file__).parent / 'rgb', app / 'src/pad_matrix', dirs_exist_ok=True)
    rgb = app / 'src/rgb_underglow.c'
    replace(rgb, 'enum rgb_underglow_effect {', '#include "pad_matrix/count.h"\nenum rgb_underglow_effect {', 'pad_matrix/count.h')
    replace(rgb, '    UNDERGLOW_EFFECT_NUMBER //', '    UNDERGLOW_EFFECT_NUMBER = 4 + PAD_MATRIX_EFFECTS //', '4 + PAD_MATRIX_EFFECTS')
    anchor = 'static void zmk_rgb_underglow_tick(struct k_work *work) {'
    replace(rgb, anchor, '#include "pad_matrix/matrix.h"\n' + anchor, 'pad_matrix/matrix.h')
    replace(rgb, '    switch (state.current_effect) {', '    switch (state.current_effect) {\n    default: pad_matrix_tick(state.current_effect - 4); break;', 'pad_matrix_tick(')
    import importlib.util
    source = Path(__file__).resolve().parents[2] / 'scripts/patch_link_diagnostics.py'
    spec = importlib.util.spec_from_file_location('link_diagnostics', source)
    diagnostics = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(diagnostics)
    diagnostics.peripheral(app)
    # Pad slot B only. The standalone host gets scripts/patch_nano_wake.py first.
    guard = '#if CONFIG_PAD_DUAL_IMAGE_SLOT == 1\n'
    # The CDC FIFO is drained on the same USB worker as serial_cb.
    # Yield on zero/partial writes so the next TX-ready interrupt can drain it.
    uart = app / 'src/studio/uart_rpc_transport.c'
    anchor = '            ring_buf_get_finish(tx_buf, MAX(sent, 0));'
    replace(uart, anchor, anchor + '\n' + guard + """
            if (sent <= 0 || (uint32_t)sent < claim_len) break; /* PAD_TX_BLOCKED */
#endif""", 'PAD_TX_BLOCKED')
    anchor = '            if (claim_len == 0) {\n                continue;'
    if 'VELVET_NANO_WAKE' not in uart.read_text(): replace(uart, anchor, """            if (claim_len == 0) {
#if CONFIG_PAD_DUAL_IMAGE_SLOT == 1
                break; /* PAD_TX_EMPTY */
#else
                continue;
#endif""", 'PAD_TX_EMPTY')
    for rel, anchor, body, marker in [
        ('usb.c', '    usb_enable_ret = usb_enable(usb_status_cb);',
         '    extern void pad_record_usb_init(int);\n    pad_record_usb_init(usb_enable_ret);', 'pad_record_usb_init'),
        ('activity.c', '        set_state(ZMK_ACTIVITY_SLEEP);',
         '        extern void pad_record_power(int);\n        pad_record_power(0);', 'pad_record_power(0)'),
        ('activity.c', '            zmk_pm_resume_devices();',
         '            pad_record_power(1);', 'pad_record_power(1)'),
    ]:
        replace(app / 'src' / rel, anchor, anchor + '\n' + guard + body + '\n#endif', marker)
    peripheral = app / 'src/split/bluetooth/peripheral.c'
    anchor = 'static void advertising_cb(struct k_work *work) {'
    replace(peripheral, anchor, guard + """extern void pad_record_adv(int);
extern void pad_record_link(int, uint8_t);
static void pad_retry_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(pad_retry_work, pad_retry_cb);
#endif
""" + anchor + """
#if CONFIG_PAD_DUAL_IMAGE_SLOT == 1
    if (!enabled || is_connected) return;
#endif""", 'pad_retry_work, pad_retry_cb')
    anchor = '    atomic_set(&pad_adv_at, k_uptime_get_32());'
    replace(peripheral, anchor, anchor + '\n' + guard + """    pad_record_adv(err);
    if (err < 0 && err != -EALREADY && enabled && !is_connected)
        k_work_reschedule(&pad_retry_work, K_SECONDS(3));
    else
        k_work_cancel_delayable(&pad_retry_work);
#endif""", 'pad_record_adv(err)')
    anchor = 'K_WORK_DEFINE(advertising_work, advertising_cb);'
    replace(peripheral, anchor, anchor + '\n' + guard + """static void pad_retry_cb(struct k_work *work) {
    ARG_UNUSED(work);
    if (enabled && !is_connected) k_work_submit(&advertising_work);
}
#endif""", 'pad_retry_cb(struct k_work *work) {')
    anchor = '    is_connected = (err == 0);'
    replace(peripheral, anchor, anchor + '\n' + guard + """    if (is_connected) {
        k_work_cancel_delayable(&pad_retry_work);
        pad_record_link(1, 0);
    } else if (enabled && err != BT_HCI_ERR_ADV_TIMEOUT) {
        k_work_reschedule(&pad_retry_work, K_SECONDS(3));
    }
#endif""", 'pad_record_link(1, 0)')
    anchor = '    is_connected = false;'
    replace(peripheral, anchor, anchor + '\n' + guard + """    pad_record_link(0, reason);
    /* Normally recycled() submits immediately. Cover a missed recycle. */
    if (enabled) k_work_reschedule(&pad_retry_work, K_SECONDS(3));
#endif""", 'pad_record_link(0, reason)')
if __name__ == '__main__': patch(sys.argv[1])
