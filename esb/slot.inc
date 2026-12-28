// SPDX-License-Identifier: MIT
/* Included in damex esb_link.c. The hop engine and packet dispatch belong to
 * damex. Only the two boards sharing RADIO with BLE need this ownership gate. */
#include "timeslot.h"
static struct esb_config saved_radio;
static atomic_t in_slot;
#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) || IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
static atomic_t irq_off, ready_slots, radio_signals, end_slots;
void velvet_radio_irq_seen(void);
void velvet_radio_irq_seen(void) { atomic_inc(&radio_signals); }
static void velvet_arm_radio(void) {
    /* MPSL owns the vector and priority. Only arm the line inside our grant. */
    if (!NVIC_GetEnableIRQ(RADIO_IRQn)) {
        atomic_inc(&irq_off);
        NVIC_EnableIRQ(RADIO_IRQn);
    }
}
static void velvet_signal_stats(uint32_t *out) {
    out[0] = atomic_get(&irq_off);
    out[1] = atomic_get(&ready_slots);
    out[2] = atomic_get(&radio_signals);
    out[3] = atomic_get(&end_slots);
}
#endif
#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) && IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
static atomic_t grants, starts, last_failure;
void velvet_host_radio_stats(uint32_t *values);
void velvet_host_radio_stats(uint32_t *values) {
    values[0] = atomic_get(&grants);
    values[1] = atomic_get(&starts);
    values[2] = atomic_get(&last_failure);
    values[3] = atomic_get(&velvet_rx_count);
    velvet_signal_stats(values + 4);
}
#endif

bool velvet_slot_active(void);
bool velvet_slot_active(void) {
    return atomic_get(&in_slot) != 0;
}

#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT) || IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT)
/* Preserve left key bursts across short BLE windows. Producer is serialized
 * by submit_payload's IRQ lock. The MPSL callback drains published slots. */
#define HOLD_COUNT 16
static struct esb_payload held[HOLD_COUNT];
static atomic_t head, tail, radio_timeout;
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
static atomic_t left_starts, left_queued, left_error, tx_action;
void velvet_retry_tx(void);
void velvet_retry_tx(void) { atomic_set(&tx_action, 1); }
void velvet_drop_tx(void);
void velvet_drop_tx(void) { atomic_set(&tx_action, 2); }
#endif
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
/* Zero means normal operation. A nonzero request encodes address + 1.
 * Only the MPSL START callback consumes it, after a successful radio setup. */

bool velvet_esb_pending(void);
bool velvet_esb_pending(void) { return atomic_get(&restart_address) != 0; }
void velvet_esb_restart(uint8_t next);
void velvet_esb_restart(uint8_t next) { atomic_set(&restart_address, next + 1); }
void velvet_left_stats(uint32_t *out);
void velvet_left_stats(uint32_t *out) {
    uint32_t channel = 0;
    (void)esb_get_rf_channel(&channel);
    out[0] = channel;
    out[1] = atomic_get(&left_starts);
    out[2] = atomic_get(&left_queued);
    out[3] = atomic_get(&left_ok);
    out[4] = atomic_get(&left_fail);
    out[5] = atomic_get(&left_error);
    velvet_signal_stats(out + 6);
}
#endif
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
/* The SDK clears its TX FIFO on flush and at every grant end. Copy unacked
 * key events out first. All state below is touched only in MPSL callbacks.
 * A lost ACK can duplicate an event. The receiver drops it by sequence. */
#define RESEND_COUNT 16
#define RESEND_MS 300 /* EDGE_MS. Older keys reconcile from the bitmap. */
struct resend_entry { struct esb_payload payload; uint32_t at; };
static struct resend_entry resend[RESEND_COUNT];
static unsigned resend_count, written;
static uint32_t written_at[CONFIG_ESB_TX_FIFO_SIZE];
extern unsigned velvet_tx_unacked(void);
extern const struct esb_payload *velvet_tx_peek(unsigned index);

static bool is_key_event(const struct esb_payload *p) {
    /* Only key events and keepalives (tag 0xff) carry the 16-byte history. */
    return !p->noack && p->length > 16 && p->data[0] < 0x80 && p->data[p->length - 16] == 0xfa;
}
static int write_tracked(const struct esb_payload *p, uint32_t at) {
    int err = esb_write_payload(p);
    if (!err) written_at[written++ % CONFIG_ESB_TX_FIFO_SIZE] = at;
    return err;
}
static void save_unacked(void) {
    unsigned count = velvet_tx_unacked(), keys = 0;
    for (unsigned i = 0; i < count; i++) keys += is_key_event(velvet_tx_peek(i));
    if (!keys) return;
    /* FIFO entries are older than anything still waiting for FIFO space. */
    unsigned keep = resend_count;
    if (keep > RESEND_COUNT - keys) keep = RESEND_COUNT - keys;
    memmove(&resend[keys], &resend[0], keep * sizeof(resend[0]));
    for (unsigned i = 0, out = 0; i < count; i++) {
        const struct esb_payload *p = velvet_tx_peek(i);
        if (!is_key_event(p)) continue;
        resend[out].payload = *p;
        resend[out++].at = written_at[(written - count + i) % CONFIG_ESB_TX_FIFO_SIZE];
    }
    resend_count = keys + keep;
}
static bool write_resend(void) {
    unsigned done = 0;
    int err = 0;
    uint32_t now = k_cycle_get_32();
    for (; done < resend_count; done++) {
        if (now - resend[done].at > k_ms_to_cyc_ceil32(RESEND_MS)) continue;
        err = write_tracked(&resend[done].payload, resend[done].at);
        if (err) break;
    }
    resend_count -= done;
    memmove(&resend[0], &resend[done], resend_count * sizeof(resend[0]));
    if (err) atomic_set(&left_error, err);
    return !err;
}
#endif
int velvet_slot_send(const struct esb_payload *payload);
int velvet_slot_send(const struct esb_payload *payload) {
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
    if (velvet_esb_pending()) return -EBUSY;
#endif
    unsigned int put = (unsigned int)atomic_get(&head);
    unsigned int next = (put + 1U) % HOLD_COUNT;
    if (next == (unsigned int)atomic_get(&tail)) return -ENOMEM;
    held[put] = *payload;
    atomic_set(&head, (atomic_val_t)next);
    return 0;
}

void velvet_radio_timeout(void);
void velvet_radio_timeout(void) {
    atomic_set(&radio_timeout, 1);
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
    atomic_set(&left_error, -ETIMEDOUT);
#else
    atomic_set(&last_failure, -ETIMEDOUT);
#endif
}

bool velvet_grant_retune(void);
bool velvet_grant_retune(void) {
    uint32_t channel;
    return !velvet_slot_active() || atomic_get(&radio_timeout) ||
           esb_get_rf_channel(&channel) || channel != hop_current_channel();
}

/* START, EXTEND_SUCCEEDED and the left 1 ms tick run at MPSL priority. No worker or ESB
 * event IRQ can interrupt a submission or resume one after STOPPED. */
void velvet_grant_service(void);
void velvet_grant_service(void) {
    if (velvet_grant_retune()) return;
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
    if (velvet_esb_pending()) return;
    esb_link_apply_pending();
    int action = atomic_set(&tx_action, 0);
    /* A newer write may already be retrying the failed head. Flushing under
     * a live transaction would make its ACK remove the wrong entry. */
    if (action == 2 && esb_is_idle()) {
        save_unacked();
        (void)esb_flush_tx();
    }
    if (action == 1) (void)esb_start_tx();
    if (!write_resend()) return;
#endif
    unsigned stop = (unsigned)atomic_get(&head);
    while ((unsigned)atomic_get(&tail) != stop) {
        unsigned take = (unsigned)atomic_get(&tail);
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
        int err = write_tracked(&held[take], k_cycle_get_32());
        if (err) atomic_set(&left_error, err);
        else atomic_inc(&left_queued);
#else
        int err = esb_write_payload(&held[take]);
#endif
        if (err) break;
        atomic_set(&tail, (atomic_val_t)((take + 1U) % HOLD_COUNT));
    }
}
#endif

static void ownership(zmk_split_esb_timeslot_callback_type_t signal) {
    if (signal == APP_TS_STOPPED) {
        if (!atomic_set(&in_slot, 0)) return;
#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) || IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
        /* Snapshot sticky flags before shutdown. ESB may already have cleared them. */
        if (NRF_RADIO->EVENTS_READY) atomic_inc(&ready_slots);
        if (NRF_RADIO->EVENTS_END) atomic_inc(&end_slots);
#endif
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
        save_unacked();
#endif
#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
        (void)esb_stop_rx();
#endif
        esb_disable();
        NVIC_ClearPendingIRQ(RADIO_IRQn);
        return;
    }
#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT) && IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    atomic_inc(&grants);
    atomic_set(&radio_timeout, 0);
    int err = esb_init(&saved_radio);
    if (err) {
        atomic_set(&last_failure, err);
        return;
    }
    velvet_arm_radio();
    err = esb_link_radio_setup();
    if (err) {
        atomic_set(&last_failure, err - 1000);
        esb_disable();
        return;
    }
    atomic_inc(&starts);
#elif IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
    atomic_set(&radio_timeout, 0);
    int err = esb_init(&saved_radio);
    if (err) {
        atomic_set(&left_error, err);
        return;
    }
    velvet_arm_radio();
    err = esb_link_radio_setup();
    if (err) {
        atomic_set(&left_error, err);
        esb_disable();
        return;
    }
#else
    if (esb_init(&saved_radio)) return;
    if (esb_link_radio_setup()) {
        esb_disable();
        return;
    }
#endif
    atomic_set(&in_slot, 1);
#if !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    atomic_set(&tx_action, 0);
    atomic_inc(&left_starts);
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
    if (velvet_esb_pending()) {
        /* Do not replay old presses. The next keepalive reconciles the matrix. */
        atomic_set(&tail, atomic_get(&head));
        resend_count = 0;
        atomic_set(&restart_address, 0);
    }
#endif
#endif
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT) || IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT)
    velvet_grant_service();
#endif
}
