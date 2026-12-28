from pathlib import Path
import hashlib
import shutil
import urllib.request

HOST_ADDRESS = bytes.fromhex('CA 75 2E 91')
HERE = Path(__file__).resolve().parent

def swap(path, anchor, replacement):
    text = path.read_text()
    if text.count(anchor) != 1:
        raise ValueError(f'{path}: expected one {anchor!r}')
    path.write_text(text.replace(anchor, replacement))

def slots(src, cache, mode):
    # Only the MPSL session helper, no split protocol or hop code.
    base = ('https://raw.githubusercontent.com/badjeff/zmk-feature-split-esb/'
            '63800890d4e739fc6462fdc18ae1352ff0db20d6/src/split/esb/')
    for name, digest in (
        ('timeslot.c', '5d0e4ed34dd706a47224569322727f8bacf2bb733302daf05bb188d865cf6edf'),
        ('timeslot.h', '3c8316cd893c435044219af45f75757f00929e074e5594b2bd7b98d205b28c7f')):
        data = (cache / name).read_bytes() if cache else urllib.request.urlopen(base + name, timeout=30).read()
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(name)
        (src / name).write_bytes(data)
    # Short grants fit between host BLE connection events. Preserve Nano timing.
    length = 5000 if mode == 'host' else 10000
    for key, value in [('REQUEST_TIMEOUT_US',1000000),('LENGTH_US',length),
                       ('EXT_MARGIN_MARGIN',length*2//5),('REQ_EARLIEST_MARGIN',length//5)]:
        swap(src/'timeslot.c', 'CONFIG_ZMK_SPLIT_ESB_TIMESLOT_'+key, str(value))
    if mode in ('host', 'left'):
        swap(src/'timeslot.c', 'MPSL_TIMESLOT_HFCLK_CFG_NO_GUARANTEE',
             'MPSL_TIMESLOT_HFCLK_CFG_XTAL_GUARANTEED')
    shutil.copyfile(HERE/'slot.inc', src/'velvet_slot.inc')
    (src.parent/'modules/modules.cmake').write_text('# SDK already patched for SDC\n')
    with (src.parent/'CMakeLists.txt').open('a') as f:
        f.write('\nif(CONFIG_ZMK_SPLIT_ESB)\n  target_sources(app PRIVATE $'+'{CMAKE_CURRENT_LIST_DIR}/src/timeslot.c)\nendif()\n')
    swap(src.parent/'Kconfig', '    select ESB\n', '''    select ESB
    select ESB_DYNAMIC_INTERRUPTS
    select DYNAMIC_INTERRUPTS
    select DYNAMIC_DIRECT_INTERRUPTS
    select MPSL_DYNAMIC_INTERRUPTS
    select MPSL_ASSERT_HANDLER
''')
    link = src/'esb_link.c'
    anchor = 'int esb_link_init(esb_link_rx_callback_t callback) {'
    swap(link,anchor,'#include "velvet_slot.inc"\n\n'+anchor)
    text = link.read_text()
    for start, end, body in [
        ('    error = esb_init(&config);','    hop_start();','''    saved_radio = config;
    zmk_split_esb_timeslot_init(ownership);
    zmk_split_esb_timeslot_open_session();
'''),
        ('        int stop_error = esb_stop_rx();','        esb_stat_tx_cleared();','        zmk_split_esb_timeslot_close_session();\n'),
        ('    int start_error = esb_link_role_start();','    hop_start();','    zmk_split_esb_timeslot_open_session();\n')]:
        pos=text.index(start)
        text=text[:pos]+body+text[text.index(end,pos):]
    link.write_text(text)
    swap(src/'hop.c', '    unsigned int key = irq_lock();', '''    extern bool velvet_slot_active(void);
    unsigned int key = irq_lock();
    if (!velvet_slot_active()) {
        irq_unlock(key);
        return;
    }''')
    if mode in ('left', 'host'):
        # esb_init() retunes on every grant, even when apply_channel_index
        # previously bailed out while BLE owned the radio. Recheck SDK state.
        swap(src/'hop.c', '    if (index == applied_index) {',
             '''    uint32_t tuned;
    if (index == applied_index && !esb_get_rf_channel(&tuned) &&
        tuned == hop_channels[index]) {''')
    # No exclusive RADIO boot survey while BLE is active.
    path = src/'hop_central.c'
    text = path.read_text()
    i = text.index('    uint8_t channels[HOP_COUNT];',text.index('void hop_boot_mask(void)'))
    j = text.index('    /* Pre-traffic:',i)
    path.write_text(text[:i]+"""    /* Restore the persisted mask without touching BLE-owned RADIO. */
    (void)survey_threshold_dbm;
    if (hop_policy_mask_active_count(pending_mask, HOP_COUNT) == HOP_COUNT) return;
""" + text[j:])
    path = src/'esb_link_peripheral.c'
    text = path.read_text().replace('esb_write_payload(payload)', 'velvet_slot_send(payload)')
    text = text.replace('struct radio_setting {','''extern int velvet_slot_send(const struct esb_payload *payload);
extern bool velvet_slot_active(void);

struct radio_setting {''')
    text = text.replace('int error = setting->apply(value);','int error = velvet_slot_active() ? setting->apply(value) : -EBUSY;')
    text = text.replace('int error = esb_start_tx();','int error = velvet_slot_active() ? esb_start_tx() : -EBUSY;')
    text = text.replace('    (void)esb_flush_tx();', '    if (velvet_slot_active()) (void)esb_flush_tx();')
    path.write_text(text)

def left_scan_windows(src):
    # Only the left needs to discover a different central while already linked.
    # End a quiet slot in the radio callback. Only the session thread may sleep.
    ts = src / 'timeslot.c'
    swap(ts, 'static volatile bool m_sess_open = false;', """static volatile bool m_sess_open = false;
#include <zephyr/sys/atomic.h>
static atomic_t scan_pause, rebuild_requested, session_closed;
static K_SEM_DEFINE(scan_wake, 0, 1);
void velvet_wake_radio(void);
void velvet_wake_radio(void) { k_sem_give(&scan_wake); }
static atomic_t grant_opens, grant_closes, grant_error, grant_signal, grant_fault;
static unsigned renewals;
extern bool velvet_scan_gap_allowed(void);
extern bool velvet_esb_pending(void);""")
    swap(ts, '    switch (signal_type) {', """    atomic_set(&grant_signal, signal_type);
    if (signal_type == MPSL_TIMESLOT_SIGNAL_OVERSTAYED ||
        signal_type == MPSL_TIMESLOT_SIGNAL_INVALID_RETURN)
        atomic_set(&grant_fault, signal_type);
    switch (signal_type) {""")
    swap(ts, 'void mpsl_assert_handle(const char *file, int line) {',
         'void mpsl_assert_handle(const char *file, int line) {\n    atomic_set(&grant_fault, 100 + line);')
    # The low-priority callbacks can run from a non-sleepable context.
    # Any queued call will consume the latched close/rebuild state.
    text = ts.read_text()
    i = text.index('        // failover with 1ms latency')
    j = text.index('\n    }\n}', i)
    ts.write_text(text[:i] + '        atomic_set(&grant_error, err);' + text[j:])
    swap(ts, '            err = mpsl_timeslot_session_close(id);',
         '            err = mpsl_timeslot_session_close(id);\n            if (err) atomic_set(&grant_error, err);')
    swap(ts, '        err = mpsl_timeslot_session_open(mpsl_timeslot_callback, &id);',
         """        err = mpsl_timeslot_session_open(mpsl_timeslot_callback, &id);
        if (err) atomic_set(&grant_error, err);
        else atomic_inc(&grant_opens);""")
    swap(ts, '    err = mpsl_timeslot_request(id, &timeslot_request_earliest);',
         """    err = mpsl_timeslot_request(id, &timeslot_request_earliest);
    if (err && err != -NRF_EAGAIN) atomic_set(&grant_error, err);""")
    # Publish completion after STOPPED has finished, even if close was synchronous.
    start = ts.read_text().index('case MPSL_TIMESLOT_SIGNAL_SESSION_CLOSED:')
    text = ts.read_text()
    end = text.index('            break;', start)
    assert 'set_timeslot_active_status(false);' in text[start:end]
    ts.write_text(text[:end] + """            atomic_inc(&grant_closes);
            atomic_set(&session_closed, 1);
            schedule_request(REQ_OPEN_SESSION);
""" + text[end:])
    anchor = '                signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_EXTEND;'
    swap(ts, anchor, """                /* Count across short grants too, not just consecutive extensions. */
                if (renewals < 35) ++renewals;
                if (atomic_get(&rebuild_requested) || velvet_esb_pending() || (renewals == 35 && velvet_scan_gap_allowed())) {
                    renewals = 0;
                    nrf_timer_int_disable(NRF_TIMER0, NRF_TIMER_INT_COMPARE1_MASK);
                    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE1);
                    set_timeslot_active_status(false);
                    atomic_set(&scan_pause, !velvet_esb_pending());
                    signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_END;
                    return &signal_callback_return_param;
                }
""" + anchor)
    with ts.open('a') as out:
        out.write("""
void velvet_grant_progress(uint32_t *out);
void velvet_grant_progress(uint32_t *out) {
    out[0] = atomic_get(&grant_opens);
    out[1] = atomic_get(&grant_closes);
    out[2] = atomic_get(&grant_signal);
    out[3] = atomic_get(&grant_error);
    out[4] = atomic_get(&grant_fault);
    out[5] = (m_sess_open ? 1u : 0u) | (m_in_timeslot ? 2u : 0u) |
             (atomic_get(&rebuild_requested) ? 4u : 0u) | (velvet_esb_pending() ? 8u : 0u);
}
void velvet_rebuild_session(void);
void velvet_rebuild_session(void) {
    if (!m_sess_open) return;
    atomic_set(&rebuild_requested, 1);
    schedule_request(REQ_OPEN_SESSION);
}
void velvet_kick_grant(void);
void velvet_kick_grant(void) {
    /* Active grants end via TIMER0. A stalled idle session may have lost
     * its request. Only the serialized MPSL worker calls the API. */
    if (m_sess_open && !m_in_timeslot) {
        schedule_request(REQ_OPEN_SESSION);
        schedule_request(REQ_MAKE_REQUEST);
    }
}
""")
    with (src/'esb_link.c').open('a') as out:
        out.write("""
bool velvet_scan_gap_allowed(void);
bool velvet_scan_gap_allowed(void) {
    extern uint8_t velvet_left_identity(void);
    extern bool velvet_esb_connected(void);
    static unsigned stalled;
    static uint32_t last;
    bool linked = velvet_esb_connected();
    extern bool velvet_scanning(void);
    if (!velvet_scanning() || !velvet_slot_active() || (velvet_left_identity() && linked)) {
        stalled = 0;
        return false;
    }
    if (atomic_get(&head) == atomic_get(&tail) && !resend_count && esb_is_idle()) {
        stalled = 0;
        return true;
    }
    /* Only while searching. After 10 more TIMER0 extensions with no TX
     * progress, yield via the ordinary STOPPED path so BLE can scan. */
    uint32_t done = (uint32_t)atomic_get(&left_ok) + (uint32_t)atomic_get(&left_fail);
    if (linked || done != last) {
        last = done;
        stalled = 0;
    } else if (++stalled >= 10) {
        stalled = 0;
        return true;
    }
    return false;
}
""")
    swap(src/'peripheral.c', 'void peripheral_note_key_event(uint8_t position, bool pressed) {',
         '''static atomic_t last_key_ms;
void peripheral_note_key_event(uint8_t position, bool pressed) {
    atomic_set(&last_key_ms, k_uptime_get_32());''')
    with (src/'peripheral.c').open('a') as out:
        out.write("""
bool velvet_keys_busy(void);
bool velvet_keys_busy(void) {
    if ((uint32_t)(k_uptime_get_32() - atomic_get(&last_key_ms)) < 60u) return true;
    for (size_t i = 0; i < sizeof(pressed_positions); ++i)
        if (pressed_positions[i]) return true;
    return false;
}
bool velvet_recently_typed(void);
bool velvet_recently_typed(void) {
    return (uint32_t)(k_uptime_get_32() - atomic_get(&last_key_ms)) < 3000u || velvet_keys_busy();
}
""")


def host_scan_windows(src):
    """Give BLE 25 ms after every 20 ms of ESB, only while looking for the Nano."""
    ts = src / 'timeslot.c'
    swap(ts, 'static volatile bool m_sess_open = false;', """static volatile bool m_sess_open = false;
#include <zephyr/sys/atomic.h>
static atomic_t scan_pause;
static K_SEM_DEFINE(scan_wake, 0, 1);
void velvet_wake_radio(void);
void velvet_wake_radio(void) { k_sem_give(&scan_wake); }
extern bool velvet_host_scanning(void);""")
    anchor = '                signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_EXTEND;'
    swap(ts, anchor, """                static unsigned scan_grants;
                if (!velvet_host_scanning()) scan_grants = 0;
                else if (++scan_grants >= 4) {
                    scan_grants = 0;
                    nrf_timer_int_disable(NRF_TIMER0, NRF_TIMER_INT_COMPARE1_MASK);
                    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE1);
                    set_timeslot_active_status(false);
                    atomic_set(&scan_pause, 1);
                    signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_END;
                    return &signal_callback_return_param;
                }
""" + anchor)


def adapt(mode, module, app, cache=None):
    src = module/'src'
    # Cormoran relay events are larger than upstream events. Retain stack checks.
    swap(module/'CMakeLists.txt', '-Wstack-usage=256', '-Wstack-usage=768')
    swap(src/'esb_keepalive.h', '#define ESB_KEEPALIVE_BITMAP_BYTES 8',
         '#define ESB_KEEPALIVE_BITMAP_BYTES 10')
    anchor = '    [ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_BATTERY_EVENT] = WIRE_PAYLOAD(battery_event),'
    swap(src/'esb_wire.c', anchor, anchor+'''
    [ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_RELAY_EVENT] = WIRE_PAYLOAD(relay_event),''')
    swap(src/'esb_wire.c','        memcpy(&event->data, &in[WIRE_PAYLOAD_OFFSET], size);',
        '''        memcpy(&event->data, &in[WIRE_PAYLOAD_OFFSET], size);
        if (type == ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_RELAY_EVENT) {
            if (event->data.relay_event.header.event_data_size > CONFIG_ZMK_SPLIT_RELAY_EVENT_DATA_LEN ||
                !memchr(event->data.relay_event.event_type, 0, sizeof(event->data.relay_event.event_type)))
                return 0;
        }''')
    swap(src/'peripheral.c','    memcpy(&command, bytes, sizeof(command));','''    memcpy(&command, bytes, sizeof(command));
    if (command.type == ZMK_SPLIT_TRANSPORT_CENTRAL_CMD_TYPE_RELAY_EVENT &&
        (command.data.relay_event.header.event_data_size > CONFIG_ZMK_SPLIT_RELAY_EVENT_DATA_LEN ||
         !memchr(command.data.relay_event.event_type, 0, sizeof(command.data.relay_event.event_type))))
        return;
    if (command.type == ZMK_SPLIT_TRANSPORT_CENTRAL_CMD_TYPE_INVOKE_BEHAVIOR)
        command.data.invoke_behavior.behavior_dev[sizeof(command.data.invoke_behavior.behavior_dev)-1] = 0;''')
    if mode in ('nano','left','host'):
        slots(src, cache, mode)
    if mode in ('left', 'host'):
        from shared_radio import repair_session
        repair_session(src/'timeslot.c', mode == 'left')
        from grant import serialize
        serialize(src, mode, swap)
    if mode == 'host':
        host_scan_windows(src)
        from grant import service_tick
        service_tick(src/'timeslot.c', swap)
        # Start exactly once after BT/settings initialization, not during SYS_INIT.
        swap(src/'esb_link.c',
             '    zmk_split_esb_timeslot_init(ownership);\n    zmk_split_esb_timeslot_open_session();\n    hop_start();',
             '    zmk_split_esb_timeslot_init(ownership);')
        swap(src/'esb_link.c', '    if (atomic_get(&link_ready) == 0) {',
             """    extern bool velvet_host_esb_allowed(void);
    if (!velvet_host_esb_allowed()) return 0;
    if (atomic_get(&link_ready) == 0) {""")
        swap(src/'esb_link.c', '            drained++;',
             '            drained++;\n            atomic_inc(&velvet_rx_count);')
        swap(src/'esb_link.c', 'static void on_esb_event(const struct esb_evt *event) {',
             'static atomic_t velvet_rx_count;\nstatic void on_esb_event(const struct esb_evt *event) {')
        # Keep three wire entries (unused entries zero-filled), one actual receiver pipe.
        swap(src/'hop_internal.h', '#define ESB_BEACON_PEER_COUNT DT_CHILD_NUM_STATUS_OKAY(DT_INST_CHILD(0, peripherals))',
             '#define ESB_BEACON_PEER_COUNT 3')
        swap(app/'include/zmk/split/central.h',
             '#define ZMK_SPLIT_CENTRAL_PERIPHERAL_COUNT MAX(BLE_PERIPHERAL_COUNT, WIRED_PERIPHERAL_COUNT)',
             '#define ZMK_SPLIT_CENTRAL_PERIPHERAL_COUNT 1')
        for anchor, guard in [
            ('        bool pressed = esb_keepalive_bitmap_get(target, position);', '        if (position >= 61) continue;'),
            ('    uint32_t position = event->data.key_position_event.position;', '    if (event->data.key_position_event.position >= 61) return;')]:
            swap(src/'central.c', anchor, guard + '\n' + anchor)
    if mode == 'nano':
        swap(src/'central.c', '        bool pressed = esb_keepalive_bitmap_get(target, position);',
             '        if (position >= 77 || (source == 2) != (position >= 61)) continue;\n'
             '        bool pressed = esb_keepalive_bitmap_get(target, position);')
        swap(src/'central.c', '    uint32_t position = event->data.key_position_event.position;',
             '    uint32_t position = event->data.key_position_event.position;\n'
             '    if (position >= 77 || (source == 2) != (position >= 61)) return;')
        swap(app/'include/zmk/split/central.h',
             '#define ZMK_SPLIT_CENTRAL_PERIPHERAL_COUNT MAX(BLE_PERIPHERAL_COUNT, WIRED_PERIPHERAL_COUNT)',
             '#define ZMK_SPLIT_CENTRAL_PERIPHERAL_COUNT 3')
        swap(src/'central.c','    if (esb_link_pipe_is_relay(source)) {','''    if (command.type == ZMK_SPLIT_TRANSPORT_CENTRAL_CMD_TYPE_RELAY_EVENT) {
        /* Keymap sync replies name their keyboard; Pad takes no other relays. */
        bool sync = !strncmp(command.data.relay_event.event_type, "kmsyncr", 8);
        if (sync ? command.data.relay_event.event_data[0] != source : source == 2) return 0;
    }
    if (esb_link_pipe_is_relay(source)) {''')
    if mode in ('host', 'nano'):
        with (src/'central.c').open('a') as f:
            f.write('''
#include <zmk_split_esb.h>
void velvet_esb_diagnostics(uint8_t *out);
void velvet_esb_diagnostics(uint8_t *out) {
    struct zmk_split_esb_status info;
    zmk_split_esb_get_status(&info);
    out[0] = 0;
    out[1] = info.channel;
    out[2] = info.epoch;
    out[3] = 0xe2;
    for (uint8_t i = 0; i < ESB_PERIPHERAL_COUNT; i++) {
        if (pipe_connected[i]) out[0] |= (uint8_t)BIT(i);
        out[4+i] = (uint8_t)zmk_split_esb_pipe_rssi_dbm(i);
    }
}
''')
    else:
        with (src/'esb_peripheral.c').open('a') as f:
            f.write('''
bool velvet_esb_connected(void);
bool velvet_esb_connected(void) { return hop_link_acked(); }
''')
    if mode == 'left':
        left_scan_windows(src)
        from grant import service_tick
        service_tick(src/'timeslot.c', swap)
        link = src / 'esb_link.c'
        swap(link, 'static void on_esb_event(const struct esb_evt *event) {',
             'static atomic_t left_ok, left_fail, restart_address;\nstatic void on_esb_event(const struct esb_evt *event) {')
        swap(link, '        hop_note_tx_failed();', '        atomic_inc(&left_fail);\n        hop_note_tx_failed();')
        swap(link, '        esb_link_role_tx_succeeded();',
             '        atomic_inc(&left_ok);\n        esb_link_role_tx_succeeded();')
        hop = src / 'hop_peripheral.c'
        with hop.open('a') as out:
            out.write("""
void velvet_hop_reset(void);
void velvet_hop_reset(void) {
    atomic_set(&link_acked, 0);
    atomic_set(&tx_succeeded_since_tick, 0);
    atomic_set(&tx_failed_since_tick, 0);
    atomic_set(&noack_sent_since_tick, 0);
    clear_window_attempts();
    bad_windows = sweep_windows = 0;
    degrade_undo_armed = false;
    hop_start();
}
""")
        # A fire-and-forget TX completion cannot establish a link. Missing
        # callbacks must also expire a previously locked channel.
        swap(hop, '    if (failed && !ack_proven) {',
             '    extern bool velvet_ack_window(bool proven);\n'
             '    if (!velvet_ack_window(ack_proven) || (failed && !ack_proven)) {')
        swap(hop, '    } else if (succeeded) {', '    } else if (ack_proven) {')
        anchor = 'static void keepalive_work_fn(struct k_work *work) {'
        swap(hop, anchor, (HERE/'acquire.inc').read_text() + '\n' + anchor)
        swap(hop, '    settle_link_state();', '    settle_link_state();\n    bool guided = try_host_channel();')
        swap(hop, '        if (epoch != adopted_epoch) {',
             '        if (guided) { clear_window_attempts(); } else if (epoch != adopted_epoch) {')
        # Deliberately avoid a multiple of the 15ms BLE event interval.
        swap(hop, '    esb_link_send_keepalive(esb_keepalive_peripheral_state(active, searching));',
             '    if (guided) period_ms = 17;\n    esb_link_send_keepalive(esb_keepalive_peripheral_state(active, searching));')
        # The old guard only skipped esb_init inside an already granted radio slot.
        # Hold both the initial session and any early ZMK enable until discovery.
        swap(src/'esb_link.c',
             '    zmk_split_esb_timeslot_init(ownership);\n    zmk_split_esb_timeslot_open_session();\n    hop_start();',
             '    zmk_split_esb_timeslot_init(ownership);')
        swap(src/'esb_link.c', '    if (atomic_get(&link_ready) == 0) {',
             '    extern bool velvet_target_ready(void);\n'
             '    if (!velvet_target_ready() || atomic_get(&link_ready) == 0) {')
        anchor = '    set_error = esb_set_base_address_0(base_address);'
        swap(src/'esb_link.c', anchor,
             '    extern uint8_t velvet_left_identity(void);\n'
             '    static const uint8_t host_base[] = {' + ','.join(map(str, HOST_ADDRESS)) + '};\n'
             '    int restart = atomic_get(&restart_address);\n'
             '    const uint8_t *target_base = (restart ? restart - 1 : velvet_left_identity()) ? host_base : base_address;\n'
             '    set_error = esb_set_base_address_0(target_base);')
        swap(src/'esb_link.c', 'esb_set_base_address_1(base_address)', 'esb_set_base_address_1(target_base)')
        # Do not complete a route change if the radio kept the old address.
        for name in ('address_length', 'base_address_0', 'base_address_1', 'prefixes', 'rf_channel'):
            anchor = f'        LOG_DBG("esb_set_{name} returned %d", set_error);'
            swap(link, anchor, anchor + '\n        return set_error;')
    from edges import patch
    patch(src, mode, swap)
