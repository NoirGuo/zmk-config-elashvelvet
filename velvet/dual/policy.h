/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "layout.h"
/* nice!nano Adafruit bootloader 0.9.2: usb_init sets USBD priority 2
 * (three NVIC priority bits) and enables POWER USB interrupts. A normal
 * start skips usb_init, even with a cable attached. Never use VBUS alone. */
#define VELVET_USB_POWER_IRQS (7u << 7)
#define VELVET_USB_DFU_PRIO (2u << 5)
#define VELVET_HANDOFF_COOKIE 0xadu
#define VELVET_DFU_SKIP 0x6du
enum velvet_handoff { VELVET_DIRECT, VELVET_RESET_ONCE, VELVET_AFTER_RESET };
static inline enum velvet_handoff velvet_handoff_policy(uint32_t priority, uint32_t enabled,
                                                        uint32_t gp, uint32_t gp2) {
    if (gp2 == VELVET_HANDOFF_COOKIE) return VELVET_AFTER_RESET;
    /* Leave unrelated retention values alone. */
    if (gp || gp2) return VELVET_DIRECT;
    bool usb = priority == VELVET_USB_DFU_PRIO ||
               (enabled & VELVET_USB_POWER_IRQS) == VELVET_USB_POWER_IRQS;
    return usb ? VELVET_RESET_ONCE : VELVET_DIRECT;
}
static inline uint32_t velvet_crc32(const uint8_t *p, size_t len) {
    uint32_t crc = UINT32_MAX;
    while (len--) {
        crc ^= *p++;
        for (unsigned n = 0; n < 8; n++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
/* Bit 0: mode. Bit 1, standalone only: stay until the Nano has gone away once. */
#define VELVET_MODE_HOLD 2u
static inline bool velvet_mode_record_valid(uint32_t a, uint32_t b) {
    return (a == VELVET_MODE_MAGIC || a == (VELVET_MODE_MAGIC | 1u) ||
            a == (VELVET_MODE_MAGIC | 1u | VELVET_MODE_HOLD)) && b == ~a;
}
static inline unsigned velvet_read_record(const volatile uint32_t *words, size_t count) {
    unsigned record = 0;
    for (size_t i = 0; i + 1 < count; i += 2) {
        if (velvet_mode_record_valid(words[i], words[i + 1])) record = words[i] & 3u;
    }
    return record;
}
static inline unsigned velvet_read_mode(const volatile uint32_t *words, size_t count) {
    return velvet_read_record(words, count) & 1u;
}
static inline bool velvet_vector_valid(uint32_t sp, uint32_t pc, uint32_t base, uint32_t end) {
    return sp > 0x20000000u && sp <= 0x20040000u && !(sp & 7u) &&
           (pc & 1u) && (pc & ~1u) >= base && (pc & ~1u) < end;
}
struct velvet_image_descriptor { uint32_t mode, base, length, crc; };
struct velvet_image_table { uint32_t magic, version, count, reserved; struct velvet_image_descriptor image[2]; };
/* The system workqueue beats every second. Longer than any flash or HCI wait. */
#define VELVET_STALL_MS 8000u
static inline bool velvet_stalled(uint32_t now, uint32_t last_beat) {
    return now - last_beat >= VELVET_STALL_MS;
}
struct velvet_chord_state { uint32_t held; bool swallowed, armed, pending; int64_t started; };
static inline bool velvet_chord_event(struct velvet_chord_state *s, unsigned position,
                                  bool pressed, int64_t now, bool *switch_now) {
    const uint32_t fn = 1u << 0, mode = 1u << 5;
    bool consume = position == 5 && s->swallowed;
    *switch_now = false;
    if (pressed) s->held |= 1u << position;
    else s->held &= ~(1u << position);
    if (pressed && position == 5 && s->held == (fn | mode)) {
        s->swallowed = s->armed = true; s->started = now; consume = true;
    }
    if (s->held & ~(fn | mode)) s->armed = s->pending = false;
    if (!pressed && (position == 5 || position == 0) && s->armed) {
        s->pending = now - s->started >= 2000; s->armed = false;
    }
    if (!pressed && position == 5) s->swallowed = false;
    if (!s->held && s->pending) { *switch_now = true; s->pending = false; }
    return consume;
}
