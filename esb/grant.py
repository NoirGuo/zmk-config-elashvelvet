"""Adapt only the two Velvet images sharing RADIO with the BLE controller."""



def serialize(src, mode, swap):
    ts = src / "timeslot.c"
    hop = src / "hop.c"
    text = hop.read_text()
    i = text.index("/* Retune with")
    j = text.index("uint8_t hop_current_channel", i)
    hop.write_text(text[:i] + """/* The next grant reads hop_index in esb_link_radio_setup. */
void apply_hop_channel(void) {}

""" + text[j:])
    swap(ts, "static volatile bool m_in_timeslot = false;", """static volatile bool m_in_timeslot = false;
extern void velvet_grant_service(void);
extern bool velvet_grant_retune(void);
static void velvet_quiet_timer(void) {
    nrf_timer_int_disable(NRF_TIMER0, NRF_TIMER_INT_COMPARE0_MASK |
                          NRF_TIMER_INT_COMPARE1_MASK | NRF_TIMER_INT_COMPARE2_MASK);
    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0);
    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE1);
    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE2);
}""")
    anchor = "                signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_EXTEND;"
    swap(ts, anchor, """                if (velvet_grant_retune()) {
                    nrf_timer_int_disable(NRF_TIMER0, NRF_TIMER_INT_COMPARE1_MASK);
                    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE1);
                    set_timeslot_active_status(false);
                    signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_END;
                    return &signal_callback_return_param;
                }
""" + anchor)
    swap(ts, "            // Set next trigger time to be the current + Timer expiry early",
         "            velvet_grant_service();\n            // Rearm both compares.")
    # Deep sleep closes the session from the system workqueue, which the MPSL
    # worker cannot preempt. A compare that fires in between was left pending,
    # so this top-priority callback ran forever: no sleep, no keys, no recovery.
    swap(ts, """            if (!m_sess_open) {
                signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_NONE;
                p_ret_val = &signal_callback_return_param;
                break;
            }

            if(nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0)) {""", """            if (!m_sess_open) {
                velvet_quiet_timer();
                set_timeslot_active_status(false);
                signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_END;
                return &signal_callback_return_param;
            }

            if(nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0)) {""")
    # A failed extension has already released ESB. Do not stop RX a second
    # time from a work item. The ordinary STOPPED callback owns shutdown.
    if mode == "host":
        swap(src/"esb_link_central.c", "    int error = esb_write_payload(payload);",
             """    extern int velvet_slot_send(const struct esb_payload *);
    int error = velvet_slot_send(payload);""")
        return
    p = src/"esb_link_peripheral.c"
    swap(p, "    return apply_setting(setting);", "    return 0; /* applied by the grant owner */")
    swap(src/"hop_peripheral.c", "    esb_link_apply_pending();", "")
    swap(p, "    if (velvet_slot_active()) (void)esb_flush_tx();",
         "    /* Queue saturation must not flush the live radio from this thread. */")
    text = p.read_text()
    i = text.index("static void tx_restart_work_fn(")
    j = text.index("static int send_on_pipe(", i)
    text = text[:i] + text[j:]
    text = text.replace("    k_work_submit(&tx_restart_work);",
                        "    extern void velvet_retry_tx(void);\n    velvet_retry_tx();")
    text = text.replace("    (void)k_work_cancel(&tx_restart_work);", "")
    assert 'tx_restart_work' not in text
    p.write_text(text)
    swap(src/"esb_link.c", "        int flush_error = esb_flush_tx();",
         "        extern void velvet_drop_tx(void);\n        velvet_drop_tx();\n        int flush_error = 0;")


def bound_disable(path):
    text = path.read_text()
    loop = """while (!nrf_radio_event_check(NRF_RADIO, NRF_RADIO_EVENT_DISABLED)) {
		/* wait for register to settle */
	}"""
    if text.count(loop) != 3:
        raise ValueError("Unexpected Nordic radio shutdown sequence")
    for fn, action in [("static void clear_events_restart_rx(void)\n{", "return;"),
                       ("void esb_disable(void)\n{", "break;"),
                       ("int esb_stop_rx(void)\n{", "return -ETIMEDOUT;")]:
        i = text.index(loop, text.index(fn))
        text = text[:i] + """/* Do not spin past the grant if DISABLED was consumed. */
    unsigned velvet_budget = 2048;
    while (!nrf_radio_event_check(NRF_RADIO, NRF_RADIO_EVENT_DISABLED)) {
        if (!--velvet_budget) {
            extern void velvet_radio_timeout(void);
            velvet_radio_timeout();
            """ + action + """
        }
    }""" + text[i+len(loop):]
    path.write_text(text)


def track_unacked(path):
    """Expose the PTX FIFO in order, for the MPSL callback that owns it."""
    text = path.read_text()
    anchor = "bool esb_is_idle(void)"
    if text.count(anchor) != 1 or "tx_fifo.payload[tx_fifo.front]" not in text:
        raise ValueError("Unexpected ESB TX FIFO")
    path.write_text(text.replace(anchor, """unsigned velvet_tx_unacked(void);
unsigned velvet_tx_unacked(void) { return tx_fifo.count; }
const struct esb_payload *velvet_tx_peek(unsigned index);
const struct esb_payload *velvet_tx_peek(unsigned index) {
    return tx_fifo.payload[(tx_fifo.front + index) % CONFIG_ESB_TX_FIFO_SIZE];
}

""" + anchor))


def service_tick(ts, swap):
    """Drain left keys and retries every 1 ms instead of once per 10 ms grant."""
    swap(ts, "static void set_timeslot_active_status(bool active) {", """/* TIMER0 belongs to us inside a grant. CC2 is the tick, CC3 reads the time. */
static void velvet_arm_tick(void) {
    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE2);
    nrf_timer_task_trigger(NRF_TIMER0, NRF_TIMER_TASK_CAPTURE3);
    nrf_timer_cc_set(NRF_TIMER0, NRF_TIMER_CC_CHANNEL2,
                     nrf_timer_cc_get(NRF_TIMER0, NRF_TIMER_CC_CHANNEL3) + 1000);
    nrf_timer_int_enable(NRF_TIMER0, NRF_TIMER_INT_COMPARE2_MASK);
}
static void velvet_stop_tick(void) {
    nrf_timer_int_disable(NRF_TIMER0, NRF_TIMER_INT_COMPARE2_MASK);
    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE2);
}
extern bool velvet_slot_active(void);

static void set_timeslot_active_status(bool active) {""")
    swap(ts, "            set_timeslot_active_status(true);",
         "            set_timeslot_active_status(true);\n            velvet_arm_tick();")
    # Handle the tick before the session check, so a closing session cannot
    # leave its event pending and re-enter this callback until the grant ends.
    swap(ts, '            // LOG_DBG("Signal TIMER0");', """            if (nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE2)) {
                velvet_stop_tick();
                if (m_sess_open && m_in_timeslot &&
                    !nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0)) {
                    if (velvet_slot_active() && velvet_grant_retune()) {
                        /* Move to the new channel now, not at the next extension. */
                        nrf_timer_int_disable(NRF_TIMER0, NRF_TIMER_INT_COMPARE0_MASK |
                                                          NRF_TIMER_INT_COMPARE1_MASK);
                        nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE1);
                        set_timeslot_active_status(false);
                        signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_END;
                        return &signal_callback_return_param;
                    }
                    velvet_grant_service();
                    velvet_arm_tick();
                }
                if (!nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0) &&
                    !nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE1)) {
                    signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_NONE;
                    return &signal_callback_return_param;
                }
            }""")
    # Every exit through COMPARE0 leaves the tick off. Only a granted
    # extension turns it on again.
    anchor = "                nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0);\n"
    swap(ts, anchor, anchor + "                velvet_stop_tick();\n")
    swap(ts, "            velvet_grant_service();\n            // Rearm both compares.",
         "            velvet_grant_service();\n            velvet_arm_tick();\n            // Rearm both compares.")
