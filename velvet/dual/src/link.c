/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include "../link.h"

LOG_MODULE_REGISTER(velvet_link, CONFIG_ZMK_LOG_LEVEL);

#if IS_ENABLED(CONFIG_VELVET_DUAL_RIGHT)
#include <zmk/ble.h>
#include <zephyr/sys/atomic.h>
#if IS_ENABLED(CONFIG_ZMK_SPLIT_ESB)
static atomic_t esb_allowed;
bool velvet_host_esb_allowed(void);
bool velvet_host_esb_allowed(void) { return atomic_get(&esb_allowed) != 0; }
static void start_esb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(start_esb_work, start_esb);
static void start_esb(struct k_work *work) {
    ARG_UNUSED(work);
    extern int esb_link_set_enabled(bool enabled);
    atomic_set(&esb_allowed, 1);
    if (esb_link_set_enabled(true)) k_work_reschedule(&start_esb_work, K_SECONDS(1));
}
/* A separate nonconnectable legacy packet lets the left find this host
 * even while the ordinary HID advertising set is connected to a computer. */
static struct bt_le_ext_adv *beacon;
static bool beacon_running;

extern uint8_t hop_current_channel(void);
static uint8_t hint[] = {VELVET_HINT_HEADER, 0};
static const struct bt_data beacon_data[] = {
    BT_DATA_BYTES(BT_DATA_UUID128_ALL, VELVET_HOST_BEACON_UUID),
    BT_DATA(BT_DATA_MANUFACTURER_DATA, hint, sizeof(hint)),
};
static void beacon_tick(struct k_work *work);
K_WORK_DELAYABLE_DEFINE(beacon_work, beacon_tick);
static void beacon_tick(struct k_work *work) {
    ARG_UNUSED(work);
    extern void velvet_esb_diagnostics(uint8_t *out);
    uint8_t status[7] = {0};
    velvet_esb_diagnostics(status);
    /* Pause the discovery beacon while the left half is connected so it stops
     * preempting ESB RX grants ~8 times/sec during typing. */
    if (status[0] & 1u) {
        if (beacon && beacon_running) {
            int stop_err = bt_le_ext_adv_stop(beacon);
            if (!stop_err || stop_err == -EALREADY) beacon_running = false;
        }
        k_work_reschedule(&beacon_work, K_MSEC(500));
        return;
    }
    int err = 0;
    if (!beacon) {
        const struct bt_le_adv_param param = {
            .id = BT_ID_DEFAULT, .options = BT_LE_ADV_OPT_USE_IDENTITY,
            .interval_min = 160, .interval_max = 240,
        };
        err = bt_le_ext_adv_create(&param, NULL, &beacon);
    }
    uint8_t channel = hop_current_channel();
    if (!err && (!beacon_running || hint[5] != channel)) {
        hint[5] = channel;
        err = bt_le_ext_adv_set_data(beacon, beacon_data, ARRAY_SIZE(beacon_data), NULL, 0);
        if (err) hint[5] = 0;
        if (!err && !beacon_running) err = bt_le_ext_adv_start(beacon, BT_LE_EXT_ADV_START_DEFAULT);
        if (!err || err == -EALREADY) beacon_running = true;
    }
    if (err && err != -EALREADY) LOG_WRN("Host beacon retry (%d)", err);
    k_work_reschedule(&beacon_work, K_MSEC(err ? 1000 : 250));
}
#else
/* Pure BLE Split host: advertise a nonconnectable beacon for the left half
 * while starting the native ZMK BLE split central transport. */
static struct bt_le_ext_adv *beacon;
static bool beacon_running;
extern int velvet_host_transport_start(void);
static const struct bt_data beacon_data[] = {
    BT_DATA_BYTES(BT_DATA_UUID128_ALL, VELVET_HOST_BEACON_UUID),
};
static void beacon_tick(struct k_work *work);
K_WORK_DELAYABLE_DEFINE(beacon_work, beacon_tick);
static void beacon_tick(struct k_work *work) {
    ARG_UNUSED(work);
    int scan_err = velvet_host_transport_start();
    int err = 0;
    if (!beacon) {
        const struct bt_le_adv_param param = {
            .id = BT_ID_DEFAULT, .options = BT_LE_ADV_OPT_USE_IDENTITY,
            .interval_min = 160, .interval_max = 240,
        };
        err = bt_le_ext_adv_create(&param, NULL, &beacon);
    }
    if (!err && !beacon_running) {
        err = bt_le_ext_adv_set_data(beacon, beacon_data, ARRAY_SIZE(beacon_data), NULL, 0);
        if (!err) err = bt_le_ext_adv_start(beacon, BT_LE_EXT_ADV_START_DEFAULT);
        if (!err || err == -EALREADY) beacon_running = true;
    }
    if (err && err != -EALREADY) LOG_WRN("Host beacon retry (%d)", err);
    if (!beacon_running || scan_err) k_work_reschedule(&beacon_work, K_SECONDS(1));
}
#endif
__attribute__((used, noinline))
void velvet_link_start(void) {
    /* settings_load() restores the old GAP name even after a UF2 update. */
    if (velvet_legacy_host_name(bt_get_name())) {
        char name[] = CONFIG_BT_DEVICE_NAME;
        int err = zmk_ble_set_device_name(name);
        if (err) LOG_WRN("Host BLE name update failed (%d)", err);
    }
#if IS_ENABLED(CONFIG_ZMK_SPLIT_ESB)
#if IS_ENABLED(CONFIG_VELVET_HOST_TRACE)
    k_work_schedule(&beacon_work, K_SECONDS(30));
    k_work_schedule(&start_esb_work, K_SECONDS(50));
#else
    k_work_schedule(&beacon_work, K_NO_WAIT);
    k_work_schedule(&start_esb_work, K_MSEC(150));
#endif
#else
    k_work_schedule(&beacon_work, K_NO_WAIT);
#endif
}
#else
#include <zephyr/sys/atomic.h>
#include <zephyr/init.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/settings/settings.h>
#include "left_history.inc"
#include <zmk/activity.h>

/* The left uses BLE only to listen for the right's nonconnectable beacon.
 * Bring up the observer before main loads Bluetooth settings. */
static atomic_t reports, matches, route_error, ack_generation;
static int observer_init(void) {
    int err = bt_enable(NULL);
    if (err && err != -EALREADY) atomic_set(&route_error, err);
    return err == -EALREADY ? 0 : err;
}
SYS_INIT(observer_init, APPLICATION, 90);

static atomic_t seen, last_seen, ready;
static volatile uint8_t target;
extern void velvet_esb_restart(uint8_t next);
extern void velvet_hop_reset(void);
extern void velvet_kick_grant(void);
extern void velvet_rebuild_session(void);
extern bool velvet_esb_pending(void);
static uint32_t last_proof, discovery_start, radio_start;
static atomic_t scanning, radio_started;
extern int esb_link_set_enabled(bool enabled);
uint32_t velvet_route_diag(void) {
    unsigned flags = atomic_get(&scanning) | ((atomic_get(&ack_generation) != 0) << 1) |
                     (atomic_get(&radio_started) << 2) | (target << 3);
    return velvet_pack_route(atomic_get(&reports), atomic_get(&matches), flags,
                             atomic_get(&route_error));
}
bool velvet_scanning(void);
bool velvet_scanning(void) { return atomic_get(&scanning) != 0; }
static bool own_scan, callback_registered;
enum scan_mode { SCAN_OFF, SCAN_NORMAL, SCAN_BOOT };
static atomic_t scan_goal, scan_stage, route_ticks;
static K_SEM_DEFINE(scan_changed, 0, 1);
static void request_scan(enum scan_mode mode) {
    atomic_set(&scan_goal, mode);
    k_sem_give(&scan_changed);
}

void velvet_left_progress(uint32_t *out);
void velvet_left_progress(uint32_t *out) {
    out[0] = atomic_get(&route_ticks);
    out[1] = atomic_get(&scan_stage);
    out[2] = atomic_get(&link_retries);
    out[3] = atomic_get(&route_error);
}
extern bool velvet_esb_connected(void);
extern void velvet_wake_radio(void);

/* Called for every key edge before it is queued. While linked, stop a running
 * background scan now rather than at the next 500 ms routing tick. */
void velvet_key_activity(void);
void velvet_key_activity(void) {
    if (!velvet_esb_connected()) return;
    if (atomic_get(&scan_goal) != SCAN_OFF) request_scan(SCAN_OFF);
    if (velvet_scanning()) velvet_wake_radio();
}

/* Only a proven ACK advances this counter. A no-ACK TX completion can
 * leave the hop engine linked even after the right stops receiving. */
bool velvet_ack_window(bool proven);
bool velvet_ack_window(bool proven) {
    /* Only called by the hop worker, once per TX window. */
    static uint32_t last;
    uint32_t now = k_uptime_get_32();
    if (velvet_esb_pending()) return false;
    if (proven) {
        last = now;
        atomic_inc(&ack_generation);
    }
    return atomic_get(&ack_generation) != 0 && velvet_ack_fresh(now, last);
}

bool velvet_target_ready(void) { return atomic_get(&ready) != 0; }
__attribute__((used, noinline))
uint8_t velvet_left_identity(void) { return target; }

static atomic_t channel_hint;
struct discovery { bool uuid; uint8_t channel; };
uint8_t velvet_host_channel(void) {
    if (!target || !velvet_host_live(atomic_get(&seen), atomic_get(&last_seen), k_uptime_get_32()))
        return 0;
    return (uint8_t)atomic_get(&channel_hint);
}
static bool match_beacon(struct bt_data *data, void *user_data) {
    struct discovery *result = user_data;
    if (data->type == BT_DATA_MANUFACTURER_DATA)
        result->channel = velvet_decode_channel(data->data, data->data_len);
    const uint8_t uuid[] = {VELVET_HOST_BEACON_UUID};
    if ((data->type == BT_DATA_UUID128_ALL || data->type == BT_DATA_UUID128_SOME) &&
        data->data_len % sizeof(uuid) == 0) {
        for (unsigned i = 0; i < data->data_len; i += sizeof(uuid)) {
            if (!memcmp(data->data + i, uuid, sizeof(uuid))) {
                result->uuid = true;
                break;
            }
        }
    }
    return true;
}
static void select_host(struct k_work *work);
K_WORK_DELAYABLE_DEFINE(select_work, select_host);
extern bool velvet_keys_busy(void);
extern bool velvet_recently_typed(void);
static void scan_recv(const struct bt_le_scan_recv_info *info, struct net_buf_simple *data) {
    ARG_UNUSED(info);
    atomic_inc(&reports);
    struct discovery match = {0};
    /* bt_data_parse consumes the buffer. Never mutate another listener's view. */
    struct net_buf_simple copy = *data;
    bt_data_parse(&copy, match_beacon, &match);
    if (!match.uuid) return;
    atomic_set(&channel_hint, match.channel);
    atomic_inc(&matches);
    atomic_set(&last_seen, k_uptime_get_32());
    atomic_set(&seen, 1);
    /* Never save settings or reboot in the Bluetooth receive callback. */
    if (velvet_target_ready() && !target) k_work_reschedule(&select_work, K_NO_WAIT);
}
static struct bt_le_scan_cb scan_callbacks = {.recv = scan_recv};
/* HCI start/stop may wait for a controller response. Never let that block
 * ESB keepalives, ACK expiry, or session recovery on the system workqueue.
 * Coalesce requests while in HCI and always apply the most recent goal. */
static void scan_thread(void *a, void *b, void *c) {
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    enum scan_mode active = SCAN_OFF;
    for (;;) {
        k_sem_take(&scan_changed, K_FOREVER);
        enum scan_mode goal = atomic_get(&scan_goal);
        if (active == goal) continue;
        if (own_scan) {
            atomic_set(&scan_stage, 3);
            int err = bt_le_scan_stop();
            if (err && err != -EALREADY) {
                atomic_set(&route_error, err);
                atomic_set(&scan_stage, 4);
                continue;
            }
        }
        active = SCAN_OFF;
        own_scan = false;
        atomic_set(&scanning, 0);
        atomic_set(&scan_stage, 0);
        goal = atomic_get(&scan_goal);
        if (goal == SCAN_OFF) continue;
        const struct bt_le_scan_param param = {
            .type = BT_LE_SCAN_TYPE_PASSIVE,
            .interval = 48, .window = goal == SCAN_BOOT ? 48 : 24,
        };
        atomic_set(&scan_stage, 1);
        int err = bt_le_scan_start(&param, NULL);
        if (err && err != -EALREADY) {
            atomic_set(&route_error, err);
            atomic_set(&scan_stage, 5);
            continue;
        }
        own_scan = !err;
        active = goal;
        atomic_set(&scanning, 1);
        atomic_set(&scan_stage, 2);
    }
}
K_THREAD_DEFINE(velvet_scan_tid, 4096, scan_thread, NULL, NULL, NULL, 5, 0, 0);

static void select_host(struct k_work *work) {
    ARG_UNUSED(work);
    int err = 0;
    atomic_inc(&route_ticks);
    if (!callback_registered) {
        bt_le_scan_cb_register(&scan_callbacks);
        callback_registered = true;
    }
    bool ready_now = velvet_target_ready();
    static atomic_val_t previous;
    uint32_t now = k_uptime_get_32();
    atomic_val_t generation = atomic_get(&ack_generation);
    bool live = velvet_host_live(atomic_get(&seen) != 0, (uint32_t)atomic_get(&last_seen), now);
    if (generation != previous) last_proof = now;
    previous = generation;
    uint32_t lost_ms = now - last_proof;
    bool linked = ready_now && velvet_esb_connected() && lost_ms < VELVET_HOST_LEASE_MS;
    /* Missing scan windows must not postpone the loss deadline. */
    enum velvet_route_step step = velvet_route_step(ready_now, target, live,
        linked, now - discovery_start, lost_ms);
    if (velvet_esb_pending()) {
        request_scan(SCAN_OFF);
        if (zmk_activity_get_state() != ZMK_ACTIVITY_SLEEP && lost_ms >= 1000u) {
            /* Even a route change may stall before the first START. */
            if (velvet_recover_lost_peer(true, lost_ms)) {
                last_proof = now;
                atomic_inc(&link_retries);
                velvet_rebuild_session();
            } else {
                velvet_kick_grant();
            }
        }
        goto retry;
    }
    bool recover = ready_now && atomic_get(&radio_started) &&
                   velvet_recover_lost_peer(generation != 0, lost_ms);
    if (step == ROUTE_RETARGET || recover) {
        if (zmk_activity_get_state() == ZMK_ACTIVITY_SLEEP ||
            generation != atomic_get(&ack_generation)) {
            k_work_reschedule(&select_work, K_MSEC(500));
            return;
        }
        /* A held key may delay changing hosts, never repair of this host. */
        bool changing = step == ROUTE_RETARGET && !velvet_keys_busy();
        if (!changing && !recover) {
            k_work_reschedule(&select_work, K_MSEC(50));
            return;
        }
        /* Hybrid dual-mode: switch to the pure BLE Split left image (Slot B)
         * when Velvet Pro's beacon is heard instead of retargeting ESB. */
        if (changing && !target) {
            extern int velvet_left_reboot_to(unsigned mode);
            if (!velvet_left_reboot_to(1)) return;
        }
        /* Both keepalive and routing run on the system workqueue. Block
         * the old TX path before publishing the new address to MPSL. */
        uint8_t next = changing ? !target : target;
        velvet_esb_restart(next);
        target = next;
        velvet_hop_reset();
        if (changing) {
            atomic_inc(&route_changes);
            atomic_set(&ack_generation, 0);
            previous = 0;
        } else {
            atomic_inc(&link_retries);
        }
        last_proof = radio_start = now;
        request_scan(SCAN_OFF);
        if (changing) velvet_kick_grant();
        else velvet_rebuild_session();
        goto retry;
    }
    /* Keep discovery during loss, defer background scans until 3 s
     * after the last key. */
    if (!(ready_now && linked && lost_ms < 1000u && velvet_recently_typed()) &&
        velvet_need_scan(ready_now, target, linked && lost_ms < 1000u, now - radio_start)) {
        request_scan(ready_now ? SCAN_NORMAL : SCAN_BOOT);
    } else {
        request_scan(SCAN_OFF);
    }
    if (!velvet_target_ready()) {
        /* The startup scan owns the radio. No keys can go to the previous peer. */
        if (step == ROUTE_WAIT) {
            k_work_reschedule(&select_work, K_MSEC(100));
            return;
        }
        target = step == ROUTE_START_HOST;
        if (target) {
            extern int velvet_left_reboot_to(unsigned mode);
            if (!velvet_left_reboot_to(1)) return;
        }
        request_scan(target ? SCAN_OFF : SCAN_NORMAL);
        atomic_set(&ready, 1);
    }
    if (!atomic_get(&radio_started)) {
        err = esb_link_set_enabled(true);
        if (err) {
            atomic_set(&route_error, err);
            goto retry;
        }
        last_proof = radio_start = k_uptime_get_32();
        atomic_set(&radio_started, 1);
    }
retry:
    k_work_reschedule(&select_work, K_MSEC(500));
}
__attribute__((used, noinline))
void velvet_link_start(void) {
    velvet_record_boot();
    discovery_start = k_uptime_get_32();
    k_work_schedule(&select_work, K_NO_WAIT);
}
#endif
