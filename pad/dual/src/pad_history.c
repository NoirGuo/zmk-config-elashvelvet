/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/drivers/hwinfo.h>
#include <zmk/event_manager.h>
#include <zmk/events/usb_conn_state_changed.h>
#include "pad_history.h"

BUILD_ASSERT(sizeof(struct pad_boot) == 48);
static struct pad_history history;
static struct pad_boot current;
static struct k_spinlock lock;
static bool loaded;
static int64_t next_save;
static void save_work(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(flush, save_work);

/* Never write flash from the USB/Bluetooth callbacks. Coalesce startup events
 * and rate limit later writes. Sleep is a separate synchronous checkpoint. */
static void changed(k_spinlock_key_t key) {
    current.last_ms = k_uptime_get_32();
    bool ready = loaded;
    k_spin_unlock(&lock, key);
    if (ready) k_work_schedule(&flush, K_MSEC(500));
}

static void save_work(struct k_work *work) {
    struct pad_history copy;
    int64_t now = k_uptime_get();
    if (work && now < next_save) {
        k_work_reschedule(&flush, K_MSEC(next_save - now));
        return;
    }
    k_spinlock_key_t key = k_spin_lock(&lock);
    if (!loaded) { k_spin_unlock(&lock,key); return; }
    history.entries[0] = current;
    copy = history;
    k_spin_unlock(&lock,key);
    next_save = now + 60000;
    int err = settings_save_one("pad_diag/history", &copy, sizeof(copy));
    key = k_spin_lock(&lock);
    current.store_error = err;
    k_spin_unlock(&lock,key);
    if (err) k_work_schedule(&flush, K_SECONDS(60));
}
static int restore(const char *name, size_t len, settings_read_cb cb, void *arg) {
    if (!name || strcmp(name,"history")) return -ENOENT;
    if (loaded || len != sizeof(history)) return 0;
    ssize_t n = cb(arg, &history, sizeof(history));
    if (n != (ssize_t)sizeof(history) || history.entries[0].version != PAD_HISTORY_VERSION)
        memset(&history, 0, sizeof(history));
    return 0;
}
static int start_history(void) {
    if (loaded) return 0;
    uint32_t reset = 0;
    if (hwinfo_get_reset_cause(&reset)) reset = 0;
    k_spinlock_key_t key = k_spin_lock(&lock);
    pad_rotate(&history, reset);
    /* USB init and settings callbacks can precede the settings commit. */
    current.boot = history.entries[0].boot;
    current.version = PAD_HISTORY_VERSION;
    current.reset = reset;
    loaded = true;
    changed(key);
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(pad_diag,"pad_diag",NULL,restore,start_history,NULL);

void pad_record_adv(int error) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    current.adv_attempts++;
    current.adv_ms = k_uptime_get_32();
    if (error && error != -EALREADY) {
        current.flags |= ADV_FAILED;
        current.adv_error = error;
    }
    changed(key);
}
void pad_record_link(int connected, uint8_t reason) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    if (connected) {
        current.flags |= LINK_UP | LINK_SEEN;
        current.connected_ms = k_uptime_get_32();
    } else {
        current.flags = (current.flags & ~LINK_UP) | DISCONNECTED;
        current.disconnected_ms = k_uptime_get_32();
        current.reason = reason;
    }
    changed(key);
}
void pad_record_usb_init(int error) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    current.flags |= USB_INIT_SEEN;
    current.usb_error = error;
    changed(key);
}
static int usb_event(const zmk_event_t *eh) {
    const struct zmk_usb_conn_state_changed *ev = as_zmk_usb_conn_state_changed(eh);
    if (ev) {
        k_spinlock_key_t key = k_spin_lock(&lock);
        current.usb = ev->conn_state;
        if (ev->conn_state == ZMK_USB_CONN_HID && zmk_usb_is_hid_ready()) current.flags |= USB_READY_SEEN;
        changed(key);
    }
    return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(pad_usb_history,usb_event);
ZMK_SUBSCRIPTION(pad_usb_history,zmk_usb_conn_state_changed);

/* Called only by ZMK's activity work on the same system queue as flush. */
void pad_record_power(int failed) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    current.flags |= SLEEP_REQUESTED;
    if (failed) current.flags |= SUSPEND_FAILED;
    else current.flags &= ~SUSPEND_FAILED;
    current.last_ms = current.sleep_ms = k_uptime_get_32();
    k_spin_unlock(&lock,key);
    save_work(NULL);
}
void pad_read_history(unsigned index, uint8_t out[48]) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    if (loaded && index < PAD_HISTORY_DEPTH)
        memcpy(out, index ? &history.entries[index] : &current, sizeof(current));
    else memset(out, 0, 48);
    k_spin_unlock(&lock,key);
}
