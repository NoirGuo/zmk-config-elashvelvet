/* SPDX-License-Identifier: MIT
 * One keymap for Dongle and standalone mode. Pure data rules, no Zephyr state.
 *
 * Entries use the Nano's view: behavior = CRC16 of its device name, Nano layer
 * numbers and Nano key positions. Each keyboard image converts at its edge. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <zephyr/sys/crc.h>

/* Profile numbers equal the ESB source numbers used by the Nano. */
enum { KS_NANO = 0, KS_VELVET = 1, KS_PAD = 2 };
enum { KS_MACROS = 4, KS_COMBOS = 4, KS_TAPS = 16 };
enum { KS_GLOBALS = KS_MACROS + KS_COMBOS, KS_FIRST_TAP, KS_OBJS = KS_FIRST_TAP + KS_TAPS };
#define KS_VELVET_KEYS 61
#define KS_PAD_KEYS 16
#define KS_KEYS_MAX (3 * KS_VELVET_KEYS)
#define KS_OBJ_DATA 155
#define KS_MACRO_NAME 24
#define KS_MACRO_BODY 128
#define KS_COMBO_POSITIONS 8
#define KS_COMBO_NAME 64
#define KS_GLOBAL_DATA 11
#define KS_TAP_NAME 24
#define KS_TAP_FIXED 34 /* number(4), three bindings(30) */
/* Object lengths above KS_OBJ_DATA are markers without data. */
#define KS_FOREIGN 254 /* host: the Nano value has no meaning on this keyboard */
#define KS_UNSYNC 255  /* the local value cannot be expressed or sent */

struct ks_key { uint16_t id; uint32_t p1, p2; } __attribute__((packed));
struct ks_obj { uint8_t len, data[KS_OBJ_DATA]; } __attribute__((packed));
/* Snapshots store each object in a cell just large enough for its kind. */
#define KS_MACRO_CELL (2 + KS_MACRO_NAME + KS_MACRO_BODY)
#define KS_COMBO_CELL (21 + KS_COMBO_POSITIONS + KS_COMBO_NAME)
#define KS_GLOBAL_CELL (1 + KS_GLOBAL_DATA)
#define KS_TAP_CELL (1 + KS_TAP_FIXED + KS_TAP_NAME)
#define KS_CELLS (KS_MACROS * KS_MACRO_CELL + KS_COMBOS * KS_COMBO_CELL + KS_GLOBAL_CELL + \
                  KS_TAPS * KS_TAP_CELL)
struct ks_snap {
    struct ks_key key[KS_KEYS_MAX];
    uint8_t cell[KS_CELLS];
    uint8_t pad[2];
} __attribute__((packed));
static inline size_t ks_cell_size(unsigned o) {
    return o < KS_MACROS ? KS_MACRO_CELL : o < KS_GLOBALS ? KS_COMBO_CELL
         : o == KS_GLOBALS ? KS_GLOBAL_CELL : KS_TAP_CELL;
}
static inline size_t ks_cell_at(unsigned o) {
    if (o <= KS_MACROS) return o * KS_MACRO_CELL;
    if (o <= KS_GLOBALS) return KS_MACROS * KS_MACRO_CELL + (o - KS_MACROS) * KS_COMBO_CELL;
    return KS_MACROS * KS_MACRO_CELL + KS_COMBOS * KS_COMBO_CELL + KS_GLOBAL_CELL +
           (o - KS_FIRST_TAP) * KS_TAP_CELL;
}
/* First byte: length or marker. */
static inline const uint8_t *ks_cell(const struct ks_snap *s, unsigned o) { return s->cell + ks_cell_at(o); }
static inline bool ks_cell_same(const struct ks_snap *a, const struct ks_snap *b, unsigned o) {
    return !memcmp(ks_cell(a, o), ks_cell(b, o), ks_cell_size(o));
}
static inline void ks_cell_load(const struct ks_snap *s, unsigned o, struct ks_obj *out) {
    memset(out, 0, sizeof(*out));
    memcpy(out, ks_cell(s, o), ks_cell_size(o));
}
static inline void ks_cell_store(struct ks_snap *s, unsigned o, const struct ks_obj *in) {
    memcpy(s->cell + ks_cell_at(o), in, ks_cell_size(o));
}
static inline bool ks_len_ok(unsigned o, size_t len) { return len < ks_cell_size(o); }
_Static_assert(sizeof(struct ks_key) == 10 && sizeof(struct ks_snap) % 4 == 0, "layout");
_Static_assert(1 + KS_MACRO_NAME + KS_MACRO_BODY <= KS_OBJ_DATA, "macro size");
_Static_assert(20 + KS_COMBO_POSITIONS + KS_COMBO_NAME <= KS_OBJ_DATA, "combo size");

static inline uint16_t ks_name_id(const char *name) {
    return crc16_ansi((const uint8_t *)name, strlen(name));
}
static inline unsigned ks_key_count(int profile) {
    return profile == KS_PAD ? 2 * KS_PAD_KEYS : KS_KEYS_MAX;
}
/* Where entry idx lives on the keyboard itself, and on the Nano. */
static inline void ks_local_addr(int profile, unsigned idx, uint8_t *layer, uint8_t *pos) {
    unsigned width = profile == KS_PAD ? KS_PAD_KEYS : KS_VELVET_KEYS;
    *layer = idx / width;
    *pos = idx % width;
}
static inline int ks_layer_to_nano(int profile, uint32_t layer) {
    if (profile == KS_PAD) return layer == 0 ? 0 : layer == 1 ? 3 : -1;
    return layer < (profile == KS_NANO ? 4u : 3u) ? (int)layer : -1;
}
static inline int ks_layer_to_local(int profile, uint32_t layer) {
    if (profile == KS_PAD) return layer == 0 ? 0 : layer == 3 ? 1 : -1;
    return layer < (profile == KS_NANO ? 4u : 3u) ? (int)layer : -1;
}
static inline void ks_nano_addr(int profile, unsigned idx, uint8_t *layer, uint8_t *pos) {
    ks_local_addr(profile, idx, layer, pos);
    if (profile == KS_PAD) {
        *layer = ks_layer_to_nano(profile, *layer);
        *pos += KS_VELVET_KEYS;
    }
}
/* Behaviors whose first parameter is a layer number. */
static inline bool ks_takes_layer(uint16_t id) {
    static const char *const names[] = {"momentary_layer", "layer_tap", "to_layer",
                                        "toggle_layer", "sticky_layer", "ltq"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (ks_name_id(names[i]) == id) return true;
    return false;
}
static inline bool ks_key_layer(int profile, struct ks_key *key, bool to_nano) {
    if (!ks_takes_layer(key->id)) return true;
    int layer = to_nano ? ks_layer_to_nano(profile, key->p1) : ks_layer_to_local(profile, key->p1);
    if (layer < 0) return false;
    key->p1 = layer;
    return true;
}
/* Pad's base layer also shows through Nano layers 1 and 2, which copy it. */
static inline uint32_t ks_mask_to_nano(int profile, uint32_t mask) {
    if (profile != KS_PAD) return mask;
    return ((mask & 1) ? 7u : 0) | ((mask & 2) ? 8u : 0);
}
/* False when a restricted combo is on no layer this keyboard has. Zero = all. */
static inline bool ks_mask_to_local(int profile, uint32_t mask, uint32_t *out) {
    if (profile == KS_NANO || !mask) { *out = mask; return true; }
    *out = profile == KS_PAD ? ((mask & 7) ? 1u : 0) | ((mask & 8) ? 2u : 0) : mask & 7;
    return *out != 0;
}
static inline int ks_pos_to_nano(int profile, uint32_t pos) {
    if (profile == KS_PAD) return pos < KS_PAD_KEYS ? (int)pos + KS_VELVET_KEYS : -1;
    return pos < (profile == KS_NANO ? KS_VELVET_KEYS + KS_PAD_KEYS : KS_VELVET_KEYS) ? (int)pos : -1;
}
static inline int ks_pos_to_local(int profile, uint32_t pos) {
    if (profile == KS_PAD)
        return pos >= KS_VELVET_KEYS && pos < KS_VELVET_KEYS + KS_PAD_KEYS
                   ? (int)pos - KS_VELVET_KEYS : -1;
    return ks_pos_to_nano(profile, pos);
}

/* Macro bodies embed behavior numbers, so rewrite each binding with map(). */
static inline bool ks_get_uvar(const uint8_t *in, size_t size, size_t *at, uint32_t *value) {
    uint32_t v = 0;
    for (unsigned shift = 0; shift <= 28 && *at < size; shift += 7) {
        uint8_t b = in[(*at)++];
        if (shift == 28 && (b & 0xf0)) return false;
        v |= (uint32_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) { *value = v; return true; }
    }
    return false;
}
static inline bool ks_put_uvar(uint8_t *out, size_t cap, size_t *at, uint32_t v) {
    do {
        if (*at >= cap) return false;
        out[(*at)++] = (v & 0x7f) | (v > 0x7f ? 0x80 : 0);
        v >>= 7;
    } while (v);
    return true;
}
/* Returns the new size, or -1 when malformed, unmappable or too large. */
static inline int ks_macro_convert(const uint8_t *in, size_t size, uint8_t *out, size_t cap,
                                   bool (*map)(struct ks_key *)) {
    size_t at = 1, n = 1;
    if (!size) return 0;
    if (in[0] != 1 || !cap) return -1;
    out[0] = 1;
    while (at < size) {
        uint8_t op = in[at++];
        uint32_t v[3];
        if (n >= cap || op < 1 || op > 5) return -1;
        out[n++] = op;
        if (op == 4) { /* delay */
            if (!ks_get_uvar(in, size, &at, v) || !ks_put_uvar(out, cap, &n, v[0])) return -1;
        } else if (op == 5) { /* packed key taps carry no behavior number */
            if (!ks_get_uvar(in, size, &at, v) || v[0] > size - at ||
                !ks_put_uvar(out, cap, &n, v[0]) || v[0] > cap - n) return -1;
            memcpy(out + n, in + at, v[0]);
            n += v[0]; at += v[0];
        } else {
            for (int i = 0; i < 3; i++) if (!ks_get_uvar(in, size, &at, &v[i])) return -1;
            if (v[0] > UINT16_MAX) return -1;
            struct ks_key key = {.id = v[0], .p1 = v[1], .p2 = v[2]};
            if (!map(&key) || !ks_put_uvar(out, cap, &n, key.id) ||
                !ks_put_uvar(out, cap, &n, key.p1) || !ks_put_uvar(out, cap, &n, key.p2)) return -1;
        }
    }
    return n;
}

static inline uint32_t ks_digest(const struct ks_snap *s, unsigned keys) {
    uint32_t crc = crc32_ieee((const uint8_t *)s->key, keys * sizeof(s->key[0]));
    return crc32_ieee_update(crc, s->cell, sizeof(s->cell));
}

/* Shared flash pages: images never write each other's settings area.
 * TA/TB: Nano snapshot after the last sync (Dongle image writes).
 * IN: the snapshot the standalone image last imported. BASE: what that image
 * actually held right after. OUT: what it held when leaving (standalone writes). */
enum { KS_TA, KS_TB, KS_IN, KS_BASE, KS_OUT, KS_PAGES };
#define KS_PAGE_SIZE 0x1000
#define KS_MAGIC 0x3259534bu /* format 2: with tap dances */
struct ks_page {
    uint32_t magic, kind, gen, aux, crc;
    struct ks_snap snap;
};
_Static_assert(sizeof(struct ks_page) <= KS_PAGE_SIZE && sizeof(struct ks_page) % 4 == 0, "page");
static inline uint32_t ks_page_crc(const struct ks_page *p) {
    uint32_t crc = crc32_ieee((const uint8_t *)p, offsetof(struct ks_page, crc));
    return crc32_ieee_update(crc, (const uint8_t *)&p->snap, sizeof(p->snap));
}
static inline bool ks_page_ok(const struct ks_page *p, uint32_t kind) {
    return p->magic == KS_MAGIC && p->kind == kind && p->crc == ks_page_crc(p);
}

/* Radio messages, at most 24 bytes. Request: op, seq, args. Reply: target, op,
 * seq, status, data. Every operation may be repeated safely. */
#define KS_REQUEST "kmsyncq"
#define KS_REPLY "kmsyncr"
#define KS_MESSAGE 24
enum { KS_NOP, KS_INFO, KS_GETKEY, KS_GETOBJ, KS_PUTKEY, KS_PUTOBJ, KS_APPLY };
enum { KS_OK, KS_BUSY, KS_UNSAVED, KS_REJECTED };
#define KS_CHUNK 19 /* object bytes per reply */
#define KS_PUT 20   /* object bytes per request */
