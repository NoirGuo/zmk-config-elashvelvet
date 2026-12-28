/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <string.h>

#define PAD_HISTORY_DEPTH 4
#define PAD_HISTORY_VERSION 1
struct pad_boot {
    uint8_t version, flags, reason, usb;
    uint32_t boot, reset, last_ms, sleep_ms, connected_ms, disconnected_ms;
    uint32_t adv_ms, adv_attempts;
    int32_t adv_error, usb_error, store_error;
};
enum pad_flag {
    LINK_UP = 1, SLEEP_REQUESTED = 2, SUSPEND_FAILED = 4, USB_READY_SEEN = 8,
    ADV_FAILED = 16, DISCONNECTED = 32, LINK_SEEN = 64, USB_INIT_SEEN = 128
};
struct pad_history { struct pad_boot entries[PAD_HISTORY_DEPTH]; };

static inline void pad_rotate(struct pad_history *h, uint32_t reset) {
    memmove(h->entries + 1, h->entries, sizeof(h->entries[0]) * (PAD_HISTORY_DEPTH - 1));
    h->entries[0] = (struct pad_boot){.version = PAD_HISTORY_VERSION,
        .boot = h->entries[1].boot + 1, .reset = reset};
}
void pad_record_adv(int error);
void pad_record_link(int connected, uint8_t reason);
void pad_record_usb_init(int error);
void pad_record_power(int failed);
void pad_read_history(unsigned index, uint8_t out[48]);
