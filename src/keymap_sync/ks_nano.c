/* SPDX-License-Identifier: MIT
 * Nano: answers keymap sync requests from Velvet's right half and Pad. */
#include <zephyr/kernel.h>
#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/split/central.h>
#include <zmk/workqueue.h>
#include "ks_logic.h"

struct request { uint8_t source, size, data[KS_MESSAGE]; };
K_MSGQ_DEFINE(ks_requests, sizeof(struct request), 4, 1);
static struct ks_nano nano;
static uint32_t last_key;
static bool typed;

static void answer(struct k_work *work) {
    ARG_UNUSED(work);
    struct request r;
    while (k_msgq_get(&ks_requests, &r, K_NO_WAIT) == 0) {
        /* Flash writes stall the radio, so never compete with typing. */
        bool busy = typed && k_uptime_get_32() - last_key < 2000;
        uint8_t blocked = busy ? KS_BUSY : ks_unsaved() ? KS_UNSAVED : KS_OK;
        struct zmk_split_relay_event_payload p = {.header.event_type_size = sizeof(KS_REPLY) - 1};
        size_t len = ks_nano_handle(&nano, &ks_local, r.source, r.data, r.size, blocked, p.event_data);
        if (!len) continue;
        ks_diag[KS_D_STATE] = r.source << 16 | r.data[0] << 8 | p.event_data[3];
        ks_diag[KS_D_RUNS]++;
        if (r.data[0] == KS_PUTKEY || r.data[0] == KS_APPLY)
            ks_diag[p.event_data[3] == KS_OK ? KS_D_WRITTEN : KS_D_REFUSED]++;
        ks_diag[KS_D_LAST_MS] = k_uptime_get_32();
        p.header.event_data_size = len;
        strcpy(p.event_type, KS_REPLY);
        /* The ESB adapter delivers this only to the keyboard in byte 0. */
        int err = zmk_split_central_send_relay_event(&p);
        if (err < 0) ks_diag[KS_D_ERROR] = err;
    }
}
static K_WORK_DEFINE(answer_work, answer);

static int receive(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *key = as_zmk_position_state_changed(eh);
    if (key) { last_key = k_uptime_get_32(); typed = true; return ZMK_EV_EVENT_BUBBLE; }
    const struct zmk_relay_event_received *e = as_zmk_relay_event_received(eh);
    if (!e || !e->event_name || strcmp(e->event_name, KS_REQUEST)) return ZMK_EV_EVENT_BUBBLE;
    /* Empty polls only fetch a waiting reply from the radio. */
    if (e->event_data_size < 2 || e->event_data_size > KS_MESSAGE || e->event_data[0] == KS_NOP)
        return ZMK_EV_EVENT_HANDLED;
    struct request r = {.source = e->source, .size = e->event_data_size};
    memcpy(r.data, e->event_data, r.size);
    if (k_msgq_put(&ks_requests, &r, K_NO_WAIT) == 0)
        k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &answer_work);
    return ZMK_EV_EVENT_HANDLED;
}
ZMK_LISTENER(ks_nano, receive);
ZMK_SUBSCRIPTION(ks_nano, zmk_relay_event_received);
ZMK_SUBSCRIPTION(ks_nano, zmk_position_state_changed);
