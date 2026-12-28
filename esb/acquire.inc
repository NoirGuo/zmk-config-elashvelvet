/* Called only by the left keepalive worker. No radio changes from BLE IRQs.
 * Try a new hint immediately, then spend a full sweep on ordinary damex
 * discovery before reusing an unchanged hint. */
extern uint8_t velvet_host_channel(void);
static bool try_host_channel(void) {
    static uint8_t last_hint;
    static unsigned ticks;
    uint8_t hint = velvet_host_channel();
    if (!hint || atomic_get(&link_acked)) {
        ticks = last_hint = 0;
        return false;
    }
    if (hint != last_hint) {
        ticks = 0;
        last_hint = hint;
    }
    const unsigned burst = 16;
    unsigned phase = ticks++ % (burst + HOP_COUNT * ESB_HOP_SWEEP_DWELL_WINDOWS);
    if (phase >= burst) return false;
    for (uint8_t i = 0; i < HOP_COUNT; i++) {
        if (hop_channel_at(i) != hint) continue;
        hop_index = i;
        sweep_windows = 0;
        degrade_undo_armed = false;
        apply_hop_channel();
        return true;
    }
    return false;
}
