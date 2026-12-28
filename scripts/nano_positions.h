/* Included only by Nano central.c. Callers serialize push/pop with a spinlock.
 * Keep ordinary transitions in order. During overload preserve final state for
 * every key, even when a disconnect releases a whole keyboard at once. */
struct nano_edge {
    uint8_t source, position;
    bool pressed;
};
static struct nano_edge nano_fifo[32];
static unsigned nano_head, nano_count;
static bool nano_overflow;
static uint8_t nano_target[ZMK_SPLIT_BLE_PERIPHERAL_COUNT][POSITION_STATE_DATA_LEN];
static uint8_t nano_delivered[ZMK_SPLIT_BLE_PERIPHERAL_COUNT][POSITION_STATE_DATA_LEN];

static void nano_mark(uint8_t *map, unsigned position, bool pressed) {
    uint8_t mask = 1U << (position % 8);
    if (pressed) map[position / 8] |= mask;
    else map[position / 8] &= ~mask;
}

static void nano_push(unsigned source, unsigned position, bool pressed) {
    if (source >= ZMK_SPLIT_BLE_PERIPHERAL_COUNT || position >= POSITION_STATE_DATA_LEN * 8) return;
    nano_mark(nano_target[source], position, pressed);
    if (nano_count == ARRAY_SIZE(nano_fifo)) nano_overflow = true;
    if (nano_overflow) return;
    nano_fifo[(nano_head + nano_count++) % ARRAY_SIZE(nano_fifo)] =
        (struct nano_edge){source, position, pressed};
}

static bool nano_pop(struct nano_edge *out) {
    if (nano_count) {
        *out = nano_fifo[nano_head];
        nano_head = (nano_head + 1) % ARRAY_SIZE(nano_fifo);
        nano_count--;
    } else if (nano_overflow) {
        for (unsigned s = 0; s < ZMK_SPLIT_BLE_PERIPHERAL_COUNT; s++) {
            for (unsigned i = 0; i < POSITION_STATE_DATA_LEN; i++) {
                unsigned delta = nano_target[s][i] ^ nano_delivered[s][i];
                if (!delta) continue;
                unsigned bit = __builtin_ctz(delta);
                *out = (struct nano_edge){s, i * 8 + bit, !!(nano_target[s][i] & (1U << bit))};
                goto deliver;
            }
        }
        nano_overflow = false;
        return false;
    } else return false;
deliver:
    nano_mark(nano_delivered[out->source], out->position, out->pressed);
    return true;
}
