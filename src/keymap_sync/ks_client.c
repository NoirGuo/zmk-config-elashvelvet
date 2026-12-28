/* SPDX-License-Identifier: MIT
 * Dongle mode on Velvet's right half or Pad: keeps the shared snapshot equal to
 * the Nano and delivers edits made in standalone mode. */
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/split/peripheral.h>
#include "ks_logic.h"

#define TYPING_MS 2000
extern bool velvet_esb_connected(void);
uint32_t ks_diag[KS_D_COUNT];
static struct ks_page work_page;
static uint8_t inbox[KS_MESSAGE];
static uint8_t expected_op, sequence;
static bool waiting;
static struct k_spinlock lock;
static K_SEM_DEFINE(arrived, 0, 1);
static uint32_t last_key;
static bool typed;

static bool typing(void) { return typed && k_uptime_get_32() - last_key < TYPING_MS; }

static int receive(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *key = as_zmk_position_state_changed(eh);
    if (key) { last_key = k_uptime_get_32(); typed = true; return ZMK_EV_EVENT_BUBBLE; }
    const struct zmk_relay_event_received *e = as_zmk_relay_event_received(eh);
    if (!e || !e->event_name || strcmp(e->event_name, KS_REPLY)) return ZMK_EV_EVENT_BUBBLE;
    const uint8_t *d = e->event_data;
    if (e->event_data_size < 4 || e->event_data_size > KS_MESSAGE || d[0] != KS_PROFILE)
        return ZMK_EV_EVENT_HANDLED;
    k_spinlock_key_t held = k_spin_lock(&lock);
    bool match = waiting && d[1] == expected_op && d[2] == sequence;
    if (match) {
        memset(inbox, 0, sizeof(inbox));
        memcpy(inbox, d, e->event_data_size);
        waiting = false;
    }
    k_spin_unlock(&lock, held);
    if (match) k_sem_give(&arrived);
    return ZMK_EV_EVENT_HANDLED;
}
ZMK_LISTENER(ks_client, receive);
ZMK_SUBSCRIPTION(ks_client, zmk_relay_event_received);
ZMK_SUBSCRIPTION(ks_client, zmk_position_state_changed);

static int post(const uint8_t *data, size_t size) {
    struct zmk_split_transport_peripheral_event event = {
        .type = ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_RELAY_EVENT,
        .data.relay_event.header = {.event_type_size = sizeof(KS_REQUEST) - 1, .event_data_size = size},
    };
    strcpy(event.data.relay_event.event_type, KS_REQUEST);
    memcpy(event.data.relay_event.event_data, data, size);
    return zmk_split_peripheral_report_event(&event);
}
/* Replies ride on radio acknowledgements, and an idle keyboard talks only every
 * two seconds, so keep polling until the answer arrives. */
static int ask(uint8_t *req, size_t size, uint8_t reply[KS_MESSAGE]) {
    k_spinlock_key_t held = k_spin_lock(&lock);
    req[1] = ++sequence;
    expected_op = req[0];
    waiting = true;
    k_spin_unlock(&lock, held);
    k_sem_reset(&arrived);
    for (int i = 0; i < 48; i++) {
        if (typing()) return -EINTR;
        if (!velvet_esb_connected()) return -ENOTCONN;
        (void)(i % 12 ? post((const uint8_t[]){KS_NOP, 0}, 2) : post(req, size));
        if (k_sem_take(&arrived, K_MSEC(15)) == 0) {
            memcpy(reply, inbox, KS_MESSAGE);
            return 0;
        }
    }
    return -ETIMEDOUT;
}
int ks_exchange(const uint8_t *req, size_t size, uint8_t reply[KS_MESSAGE], uint8_t *status) {
    uint8_t message[KS_MESSAGE];
    memcpy(message, req, size);
    int failures = 0;
    for (;;) {
        int err = ask(message, size, reply);
        if (!err) {
            *status = reply[3];
            if (*status == KS_OK || *status == KS_REJECTED) return 0;
            k_sleep(K_SECONDS(2)); /* typing, or unsaved edits in Studio */
        } else if (err == -EINTR) {
            k_sleep(K_SECONDS(1));
        } else if (++failures >= 3) {
            return err;
        } else {
            k_sleep(K_MSEC(200));
        }
    }
}

static void run(void *a, void *b, void *c) {
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    k_sleep(K_SECONDS(3));
    for (;;) {
        if (velvet_esb_connected() && !typing()) {
            int result = ks_client_pass(KS_PROFILE, &work_page);
            ks_diag[KS_D_STATE] = result;
            if (result < 0) ks_diag[KS_D_ERROR] = result;
            else ks_diag[KS_D_RUNS]++;
            const struct ks_page *last = ks_latest();
            ks_diag[KS_D_GEN] = last ? last->gen : 0;
            ks_diag[KS_D_LAST_MS] = k_uptime_get_32();
        }
        k_sleep(K_SECONDS(5));
    }
}
/* Below every keyboard thread, so sync never delays a key. */
K_THREAD_DEFINE(ks_client_thread, 2048, run, NULL, NULL, NULL, K_LOWEST_APPLICATION_THREAD_PRIO, 0, 0);
