"""Keep Studio and USB from freezing a keyboard host, after west has run.
Nano gets everything. The right and Pad standalone images get patch_host()
only: same Studio transports, but the watchdog is disabled there."""
from pathlib import Path
import sys


def edit(path, changes):
    text = path.read_text()
    marker = '/* VELVET_NANO_WAKE */'
    if marker in text:
        return
    for old, new, count in changes:
        if text.count(old) != count:
            raise ValueError(f'{path}: unexpected upstream source at {old!r}')
        text = text.replace(old, new)
    path.write_text(marker + '\n' + text)


def patch_host(app):
    studio = app / 'src/studio'
    # CDC drains its FIFO on the same USB queue as serial_cb. A full FIFO cannot
    # make progress until this callback returns. Leave unsent bytes for TX-ready.
    edit(studio / 'uart_rpc_transport.c', [
        ('if (claim_len == 0) {\n                continue;',
         'if (claim_len == 0) {\n                break;', 1),
        ('ring_buf_get_finish(tx_buf, MAX(sent, 0));',
         '''ring_buf_get_finish(tx_buf, MAX(sent, 0));
            if (sent <= 0 || (uint32_t)sent < claim_len) break;''', 1),
    ])
    # A full BLE RX ring must not spin in the Bluetooth callback either.
    edit(studio / 'gatt_rpc_transport.c', [
        ('    while (copied < len) {', '''    if (ring_buf_space_get(rpc_buf) < len) {
        zmk_rpc_rx_notify();
        return BT_GATT_ERR(BT_ATT_ERR_INSUFFICIENT_RESOURCES);
    }
    while (copied < len) {''', 1),
        ('        if (claim_len > 0) {', '''        if (claim_len == 0) {
            zmk_rpc_rx_notify();
            return BT_GATT_ERR(BT_ATT_ERR_INSUFFICIENT_RESOURCES);
        }
        if (claim_len > 0) {''', 1),
        ('if (ret < 0) {\n            return;\n        }\n\n        uint16_t added',
         'if (ret < 0) {\n            bt_conn_unref(conn);\n            return;\n        }\n\n        uint16_t added', 1),
    ])
    # Bound all waits in a single response on sysworkq. A Studio thread can
    # stream a large keymap indefinitely as long as the transport makes progress.
    anchor = 'static bool rpc_tx_buffer_write('
    edit(studio / 'rpc.c', [
        (anchor, '''static bool nano_on_sysq(void) {
    return k_current_get() == k_work_queue_thread_get(&k_sys_work_q);
}
/* Only the owner of rpc_transport_mutex encodes a response. */
static uint32_t nano_tx_started;
static bool nano_tx_stalled(uint32_t last_progress) {
    uint32_t now = k_uptime_get_32();
    return nano_on_sysq() ? now - nano_tx_started >= 15U : now - last_progress >= 1000U;
}

''' + anchor, 1),
        ('    size_t written = 0;', '''    size_t written = 0;
    uint32_t progress = k_uptime_get_32();
    if (!count) return true;''', 1),
        ('            /* The TX ring buffer is full.', '''            if (nano_tx_stalled(progress)) return false;
            /* The TX ring buffer is full.''', 1),
        ('        written += (write_idx - escapes_written);', '''        written += (write_idx - escapes_written);
        progress = k_uptime_get_32();''', 1),
        ('    k_mutex_lock(&rpc_transport_mutex, K_FOREVER);\n\n    if (!selected_transport)',
         '''    if (k_mutex_lock(&rpc_transport_mutex, nano_on_sysq() ? K_NO_WAIT : K_MSEC(1000)))
        return -EBUSY;
    nano_tx_started = k_uptime_get_32();

    if (!selected_transport)''', 1),
        ('if (i > 1000) {','if (i > 1000 || (nano_on_sysq() && nano_tx_stalled(nano_tx_started))) {', 2),
        ('static void refresh_selected_transport(void) {', '''static void refresh_selected_transport(void);
static void nano_refresh(struct k_work *work) {
    ARG_UNUSED(work);
    refresh_selected_transport();
}
static K_WORK_DELAYABLE_DEFINE(nano_refresh_work, nano_refresh);
static void refresh_selected_transport(void) {''', 1),
        ('    k_mutex_lock(&rpc_transport_mutex, K_FOREVER);', '''    if (k_mutex_lock(&rpc_transport_mutex, K_NO_WAIT)) {
        k_work_reschedule(&nano_refresh_work, K_MSEC(20));
        return;
    }''', 1),
    ])

    # During suspend ZMK only requests a remote wake. Publish the latest HID
    # state after resume, including a release that happened while the Mac slept.
    # Never replay a saved press, clear held keys or repeat relative mouse motion.
    anchor = 'static void raise_usb_status_changed_event('
    edit(app / 'src/usb.c', [
        (anchor, '''#include <zmk/endpoints.h>
static atomic_t nano_resync;
static void nano_restore_hid(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(nano_restore_work, nano_restore_hid);
static void nano_restore_hid(struct k_work *work) {
    ARG_UNUSED(work);
    atomic_val_t budget = atomic_get(&nano_resync);
    if (budget <= 0 || !zmk_usb_is_hid_ready() ||
        zmk_usb_get_status() == USB_DC_SUSPEND ||
        zmk_endpoint_get_selected().transport != ZMK_TRANSPORT_USB) return;
    int keyboard = zmk_usb_hid_send_keyboard_report();
    int consumer = zmk_usb_hid_send_consumer_report();
    atomic_val_t remaining = (keyboard || consumer) ? budget - 1 : 0;
    if (atomic_cas(&nano_resync, budget, remaining) && remaining > 0)
        k_work_reschedule(&nano_restore_work, K_MSEC(40));
}

''' + anchor, 1),
        ('    usb_status = status;', '''    usb_status = status;
    if (status == USB_DC_SUSPEND || status == USB_DC_DISCONNECTED || status == USB_DC_RESET)
        atomic_set(&nano_resync, 0);''', 1),
        ('    k_work_submit(&usb_status_notifier_work);', '''    k_work_submit(&usb_status_notifier_work);
    if (status == USB_DC_RESUME || status == USB_DC_CONFIGURED) {
        atomic_set(&nano_resync, 3);
        k_work_reschedule(&nano_restore_work, K_MSEC(25));
    }''', 1),
    ])


def patch(app, zephyr, watchdog):
    patch_host(app)
    # Capture only the executing system handler. Never log keys or RPC payloads.
    edit(zephyr / 'kernel/work.c', [
        ('\t\thandler(work);', '''        extern volatile uintptr_t velvet_running_handler;
        if (queue == &k_sys_work_q) velvet_running_handler = (uintptr_t)handler;
        handler(work);
        if (queue == &k_sys_work_q) velvet_running_handler = 0;''', 1),
        ('#include <zephyr/kernel.h>', '''#include <zephyr/kernel.h>
volatile uintptr_t velvet_running_handler;''', 1),
    ])
    anchor = 'static void watchdog_freeze_channel_fired('
    edit(watchdog / 'src/watchdog_freeze.c', [
        (anchor, '''extern volatile uintptr_t velvet_running_handler;
static volatile uint32_t nano_last_freeze[3] __noinit;
void velvet_freeze_snapshot(uint32_t *handler, uint32_t *seconds);
void velvet_freeze_snapshot(uint32_t *handler, uint32_t *seconds) {
    *handler = 0;
    *seconds = 0;
    if ((nano_last_freeze[0] ^ nano_last_freeze[1] ^ nano_last_freeze[2]) == 0x564c5431U) {
        *handler = nano_last_freeze[0];
        *seconds = nano_last_freeze[1];
    }
}
''' + anchor, 1),
        ('    rec.detail.freeze.channel_id = (uint8_t)channel_id;', '''    if (mon->get_queue == get_sys_work_q) {
        nano_last_freeze[0] = (uint32_t)velvet_running_handler;
        nano_last_freeze[1] = rec.uptime_s;
        nano_last_freeze[2] = 0x564c5431U ^ nano_last_freeze[0] ^ nano_last_freeze[1];
    }
    rec.detail.freeze.channel_id = (uint8_t)channel_id;''', 1),
    ])


if __name__ == '__main__':
    paths = list(map(Path, sys.argv[1:]))
    patch_host(*paths) if len(paths) == 1 else patch(*paths)
