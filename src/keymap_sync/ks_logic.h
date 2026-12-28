/* SPDX-License-Identifier: MIT
 * Sync decisions, shared with the desktop simulation in tests/. */
#pragma once
#include <errno.h>
#include "ks_local.h"

const struct ks_page *ks_page_at(unsigned page);
int ks_page_store(unsigned page, struct ks_page *p); /* fills magic, kind, crc */

static inline void ks_take(const struct ks_ops *ops, int profile, struct ks_snap *out) {
    memset(out, 0, sizeof(*out));
    for (unsigned i = 0; i < ks_key_count(profile); i++) {
        uint8_t layer, pos;
        ks_local_addr(profile, i, &layer, &pos);
        ops->read_key(layer, pos, &out->key[i]);
    }
    struct ks_obj obj;
    for (unsigned i = 0; i < KS_OBJS; i++) {
        ops->read_obj(i, &obj);
        ks_cell_store(out, i, &obj);
    }
}
/* Newest valid Nano snapshot, or NULL. */
static inline const struct ks_page *ks_latest(void) {
    const struct ks_page *a = ks_page_at(KS_TA), *b = ks_page_at(KS_TB);
    bool ok_a = ks_page_ok(a, KS_TA), ok_b = ks_page_ok(b, KS_TB);
    if (ok_a && ok_b) return b->gen > a->gen ? b : a;
    return ok_a ? a : ok_b ? b : NULL;
}

/* ---- Nano: stateless service, keeps no copy of the tables ---- */
struct ks_nano {
    struct ks_obj obj, stage;
    uint8_t owner;
};
static inline uint32_t ks_nano_digest(struct ks_nano *n, const struct ks_ops *ops, int target) {
    uint32_t crc = 0;
    for (unsigned i = 0; i < ks_key_count(target); i++) {
        uint8_t layer, pos;
        struct ks_key key;
        ks_nano_addr(target, i, &layer, &pos);
        ops->read_key(layer, pos, &key);
        crc = crc32_ieee_update(crc, (const uint8_t *)&key, sizeof(key));
    }
    for (unsigned i = 0; i < KS_OBJS; i++) {
        ops->read_obj(i, &n->obj);
        crc = crc32_ieee_update(crc, (const uint8_t *)&n->obj, ks_cell_size(i));
    }
    return crc;
}
static inline int ks_nano_put_key(const struct ks_ops *ops, int target, unsigned idx,
                                  const struct ks_key *key) {
    uint8_t layer, pos;
    struct ks_key old, copy;
    ks_nano_addr(target, idx, &layer, &pos);
    ops->read_key(layer, pos, &old);
    int err = ops->write_key(layer, pos, key);
    if (err < 0) return err;
    if (target == KS_PAD && layer == 0) {
        for (uint8_t l = 1; l < 3; l++) {
            ops->read_key(l, pos, &copy);
            if (!memcmp(&copy, &old, sizeof(old))) (void)ops->write_key(l, pos, key);
        }
    }
    return ops->save_keys();
}
/* Returns the reply length, 0 for none. blocked is KS_OK, KS_BUSY or KS_UNSAVED. */
static inline size_t ks_nano_handle(struct ks_nano *n, const struct ks_ops *ops, uint8_t source,
                                    const uint8_t *req, size_t size, uint8_t blocked,
                                    uint8_t reply[KS_MESSAGE]) {
    if ((source != KS_VELVET && source != KS_PAD) || size < 2 || size > KS_MESSAGE ||
        req[0] == KS_NOP) return 0;
    size_t len = 4;
    uint8_t status = KS_REJECTED;
    memset(reply, 0, KS_MESSAGE);
    reply[0] = source; reply[1] = req[0]; reply[2] = req[1];
    if (blocked != KS_OK) { reply[3] = blocked; return len; }
    switch (req[0]) {
    case KS_INFO: {
        uint32_t digest = ks_nano_digest(n, ops, source);
        memcpy(reply + 4, &digest, 4);
        len = 8; status = KS_OK;
        break;
    }
    case KS_GETKEY:
        if (size != 3 || req[2] >= ks_key_count(source)) break;
        for (unsigned i = 0; i < 2 && req[2] + i < ks_key_count(source); i++) {
            uint8_t layer, pos;
            struct ks_key key;
            ks_nano_addr(source, req[2] + i, &layer, &pos);
            ops->read_key(layer, pos, &key);
            memcpy(reply + len, &key, sizeof(key));
            len += sizeof(key);
        }
        status = KS_OK;
        break;
    case KS_GETOBJ:
        if (size != 4 || req[2] >= KS_OBJS || req[3] >= KS_OBJ_DATA) break;
        ops->read_obj(req[2], &n->obj);
        reply[4] = n->obj.len;
        len = 5 + (KS_OBJ_DATA - req[3] < KS_CHUNK ? KS_OBJ_DATA - req[3] : KS_CHUNK);
        memcpy(reply + 5, n->obj.data + req[3], len - 5);
        status = KS_OK;
        break;
    case KS_PUTKEY: {
        struct ks_key key;
        if (size != 3 + sizeof(key) || req[2] >= ks_key_count(source)) break;
        memcpy(&key, req + 3, sizeof(key));
        if (ks_nano_put_key(ops, source, req[2], &key) >= 0) status = KS_OK;
        break;
    }
    case KS_PUTOBJ:
        if (size < 5 || req[2] >= KS_OBJS || !ks_len_ok(req[2], req[3] + size - 4)) break;
        if (req[3] == 0) memset(&n->stage, 0, sizeof(n->stage));
        n->owner = source;
        memcpy(n->stage.data + req[3], req + 4, size - 4);
        status = KS_OK;
        break;
    case KS_APPLY: {
        uint32_t crc;
        if (size != 8 || req[2] >= KS_OBJS || !ks_len_ok(req[2], req[3])) break;
        memcpy(&crc, req + 4, 4);
        if (req[3] == 0) {
            memset(&n->stage, 0, sizeof(n->stage));
        } else if (n->owner != source || crc32_ieee(n->stage.data, req[3]) != crc) break;
        n->stage.len = req[3];
        if (ops->write_obj(req[2], &n->stage) >= 0) status = KS_OK;
        break;
    }
    }
    reply[3] = status;
    return len;
}

/* ---- Keyboard in Dongle mode: does the work ---- */
/* Sends one request; waits while the Nano is busy. 0 or a negative error;
 * *status is KS_OK or KS_REJECTED. */
int ks_exchange(const uint8_t *req, size_t size, uint8_t reply[KS_MESSAGE], uint8_t *status);

static inline int ks_ask_digest(uint32_t *digest) {
    uint8_t reply[KS_MESSAGE], status;
    int err = ks_exchange((uint8_t[]){KS_INFO, 0}, 2, reply, &status);
    if (err || status) return err ? err : -EIO;
    memcpy(digest, reply + 4, 4);
    return 0;
}
static inline int ks_fetch(int profile, struct ks_snap *out, uint32_t *digest) {
    uint8_t reply[KS_MESSAGE], status;
    unsigned keys = ks_key_count(profile);
    memset(out, 0, sizeof(*out));
    for (unsigned i = 0; i < keys; i += 2) {
        int err = ks_exchange((uint8_t[]){KS_GETKEY, 0, i}, 3, reply, &status);
        if (err || status) return err ? err : -EIO;
        memcpy(&out->key[i], reply + 4, (i + 1 < keys ? 2 : 1) * sizeof(out->key[0]));
    }
    for (unsigned o = 0; o < KS_OBJS; o++) {
        struct ks_obj obj = {0};
        unsigned at = 0, len;
        do {
            int err = ks_exchange((uint8_t[]){KS_GETOBJ, 0, o, at}, 4, reply, &status);
            if (err || status) return err ? err : -EIO;
            obj.len = reply[4];
            len = ks_len_ok(o, reply[4]) ? reply[4] : 0;
            unsigned n = len > at ? len - at : 0;
            if (n > KS_CHUNK) n = KS_CHUNK;
            memcpy(obj.data + at, reply + 5, n);
            at += KS_CHUNK;
        } while (at < len);
        ks_cell_store(out, o, &obj);
    }
    /* The Nano may have changed between messages. */
    int err = ks_ask_digest(digest);
    return err ? err : *digest == ks_digest(out, keys) ? 0 : -EAGAIN;
}
static inline int ks_push_obj(unsigned o, const struct ks_obj *in, uint8_t *status) {
    uint8_t req[KS_MESSAGE], reply[KS_MESSAGE];
    for (unsigned at = 0; at < in->len; at += KS_PUT) {
        unsigned n = in->len - at < KS_PUT ? in->len - at : KS_PUT;
        req[0] = KS_PUTOBJ; req[2] = o; req[3] = at;
        memcpy(req + 4, in->data + at, n);
        int err = ks_exchange(req, 4 + n, reply, status);
        if (err || *status) return err;
    }
    uint32_t crc = crc32_ieee(in->data, in->len);
    req[0] = KS_APPLY; req[2] = o; req[3] = in->len;
    memcpy(req + 4, &crc, 4);
    return ks_exchange(req, 8, reply, status);
}
/* Edits made in standalone mode go to the Nano unless the Nano entry changed
 * as well; then the Nano wins. nano holds a fresh snapshot. */
static inline int ks_push(int profile, const struct ks_snap *nano, const struct ks_page *last) {
    const struct ks_snap *base = &ks_page_at(KS_BASE)->snap, *now = &ks_page_at(KS_OUT)->snap;
    uint8_t status;
    int sent = 0;
    /* Objects first: a key may refer to a macro slot. */
    for (unsigned o = 0; o < KS_OBJS; o++) {
        struct ks_obj mine;
        if (ks_cell_same(now, base, o) || !ks_len_ok(o, *ks_cell(now, o)) ||
            *ks_cell(base, o) == KS_FOREIGN || ks_cell_same(now, nano, o) ||
            !ks_cell_same(nano, &last->snap, o)) continue;
        ks_cell_load(now, o, &mine);
        int err = ks_push_obj(o, &mine, &status);
        if (err) return err;
        ks_diag[status ? KS_D_REFUSED : KS_D_WRITTEN]++;
        sent++;
    }
    for (unsigned i = 0; i < ks_key_count(profile); i++) {
        const struct ks_key *mine = &now->key[i];
        if (!memcmp(mine, &base->key[i], sizeof(*mine)) || !mine->id ||
            !memcmp(mine, &nano->key[i], sizeof(*mine)) ||
            memcmp(&nano->key[i], &last->snap.key[i], sizeof(*mine))) continue;
        uint8_t req[3 + sizeof(*mine)] = {KS_PUTKEY, 0, i}, reply[KS_MESSAGE];
        memcpy(req + 3, mine, sizeof(*mine));
        int err = ks_exchange(req, sizeof(req), reply, &status);
        if (err) return err;
        ks_diag[status ? KS_D_REFUSED : KS_D_WRITTEN]++;
        sent++;
    }
    return sent;
}
/* One pass. 1: snapshot updated, 0: nothing to do, negative: try again later. */
static inline int ks_client_pass(int profile, struct ks_page *work) {
    const struct ks_page *last = ks_latest();
    const struct ks_page *out = ks_page_at(KS_OUT), *base = ks_page_at(KS_BASE);
    bool out_ok = ks_page_ok(out, KS_OUT);
    bool pending = last && out_ok && out->aux != last->aux && out->gen == last->gen &&
                   ks_page_ok(base, KS_BASE) && base->gen == last->gen;
    unsigned keys = ks_key_count(profile);
    uint32_t digest;
    int err = ks_ask_digest(&digest);
    if (err) return err;
    if (last && !pending && digest == ks_digest(&last->snap, keys)) return 0;
    err = ks_fetch(profile, &work->snap, &digest);
    if (err) return err;
    if (pending) {
        int sent = ks_push(profile, &work->snap, last);
        if (sent < 0) return sent;
        if (sent && (err = ks_fetch(profile, &work->snap, &digest))) return err;
    }
    uint32_t gen = 0;
    for (unsigned i = 0; i < KS_PAGES; i++) {
        const struct ks_page *p = ks_page_at(i);
        if (ks_page_ok(p, i) && p->gen > gen) gen = p->gen;
    }
    work->gen = gen + 1;
    work->aux = out_ok ? out->aux : last ? last->aux : 0;
    err = ks_page_store(last == ks_page_at(KS_TA) ? KS_TB : KS_TA, work);
    return err < 0 ? err : 1;
}

/* ---- Keyboard in standalone mode ---- */
/* Apply what changed on the Nano since the previous import; the first import
 * takes everything. 1: imported, 0: already current, negative: failed. */
static inline int ks_host_import(const struct ks_ops *ops, int profile, struct ks_page *work) {
    const struct ks_page *t = ks_latest(), *in = ks_page_at(KS_IN), *base = ks_page_at(KS_BASE);
    if (!t) return 0;
    bool known = ks_page_ok(in, KS_IN), base_ok = ks_page_ok(base, KS_BASE);
    if (known && base_ok && in->gen == t->gen && base->gen == t->gen) return 0;
    struct ks_obj obj;
    bool foreign[KS_OBJS], unsent[KS_OBJS] = {0};
    for (unsigned o = 0; o < KS_OBJS; o++) {
        foreign[o] = known && base_ok && *ks_cell(&base->snap, o) == KS_FOREIGN;
        uint8_t len = *ks_cell(&t->snap, o);
        if ((len && !ks_len_ok(o, len)) || (known && ks_cell_same(&t->snap, &in->snap, o))) continue;
        /* First sync: keep a tap dance the Nano has no entry for, and send it. */
        if (!known && !len && o >= KS_FIRST_TAP) { unsent[o] = true; continue; }
        ks_cell_load(&t->snap, o, &obj);
        int err = ops->write_obj(o, &obj);
        foreign[o] = err == -ENOTSUP;
        if (foreign[o]) err = ops->write_obj(o, &(const struct ks_obj){0});
        ks_diag[err < 0 ? KS_D_REFUSED : KS_D_WRITTEN]++;
    }
    for (unsigned i = 0; i < ks_key_count(profile); i++) {
        const struct ks_key *want = &t->snap.key[i];
        if (!want->id || (known && !memcmp(want, &in->snap.key[i], sizeof(*want)))) continue;
        /* The Nano leaves Pad's lighting and bootloader keys empty. */
        if (!known && profile == KS_PAD && i >= KS_PAD_KEYS && want->id == ks_name_id("none"))
            continue;
        uint8_t layer, pos;
        ks_local_addr(profile, i, &layer, &pos);
        ks_diag[ops->write_key(layer, pos, want) < 0 ? KS_D_REFUSED : KS_D_WRITTEN]++;
    }
    int err = ops->save_keys();
    if (err < 0) return err;
    ks_take(ops, profile, &work->snap);
    for (unsigned o = 0; o < KS_OBJS; o++) {
        if (!foreign[o] && !unsent[o]) continue;
        obj = (struct ks_obj){.len = foreign[o] ? KS_FOREIGN : 0};
        ks_cell_store(&work->snap, o, &obj);
    }
    work->gen = t->gen; work->aux = 0;
    err = ks_page_store(KS_BASE, work);
    if (err < 0) return err;
    work->snap = t->snap;
    err = ks_page_store(KS_IN, work); /* last: marks the import complete */
    return err < 0 ? err : 1;
}
/* Before leaving standalone mode. Unsaved edits must already be discarded. */
static inline int ks_host_export(const struct ks_ops *ops, int profile, struct ks_page *work) {
    const struct ks_page *t = ks_latest(), *in = ks_page_at(KS_IN), *base = ks_page_at(KS_BASE);
    const struct ks_page *out = ks_page_at(KS_OUT);
    if (!t || !ks_page_ok(in, KS_IN) || !ks_page_ok(base, KS_BASE) ||
        in->gen != t->gen || base->gen != t->gen) return 0;
    bool out_ok = ks_page_ok(out, KS_OUT);
    ks_take(ops, profile, &work->snap);
    for (unsigned o = 0; o < KS_OBJS; o++)
        if (*ks_cell(&base->snap, o) == KS_FOREIGN)
            memcpy(work->snap.cell + ks_cell_at(o), ks_cell(&base->snap, o), ks_cell_size(o));
    bool stale = out_ok && out->aux != t->aux; /* an older, unsent copy exists */
    if (!stale && !memcmp(&work->snap, &base->snap, sizeof(work->snap))) return 0;
    work->gen = t->gen;
    work->aux = (out_ok && out->aux > t->aux ? out->aux : t->aux) + 1;
    int err = ks_page_store(KS_OUT, work);
    return err < 0 ? err : 1;
}
