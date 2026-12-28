/* SPDX-License-Identifier: MIT
 * Runs the real decisions of all three images against fake keyboards. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../ks_logic.h"

uint32_t ks_diag[KS_D_COUNT];
static uint32_t flash[KS_PAGES][KS_PAGE_SIZE / 4];
static int store_budget = -1, stores;
const struct ks_page *ks_page_at(unsigned p) { return (const void *)flash[p]; }
int ks_page_store(unsigned page, struct ks_page *p) {
    memset(flash[page], 0xff, KS_PAGE_SIZE);
    if (store_budget == 0) return -EIO; /* power lost after the erase */
    if (store_budget > 0) store_budget--;
    p->magic = KS_MAGIC; p->kind = page; p->crc = ks_page_crc(p);
    memcpy(flash[page], p, sizeof(*p));
    stores++;
    return 0;
}

/* The Nano stores entries as sent; the host in its own layers and positions. */
static struct ks_key nano_key[4][77], host_key[3][61];
static struct ks_obj nano_obj[KS_OBJS], host_obj[KS_OBJS];
static int profile;
static uint16_t kp, mo, none, rgb, boot;
static struct ks_key K(uint16_t id, uint32_t p1) { return (struct ks_key){id, p1, 0}; }
static bool same(struct ks_key a, struct ks_key b) { return !memcmp(&a, &b, sizeof(a)); }

static void nr(uint8_t l, uint8_t p, struct ks_key *o) { assert(l < 4 && p < 77); *o = nano_key[l][p]; }
static int nw(uint8_t l, uint8_t p, const struct ks_key *k) {
    if (k->id == rgb || k->id == boot) return -ENOTSUP;
    nano_key[l][p] = *k; return 0;
}
static int ok(void) { return 0; }
static void nro(unsigned i, struct ks_obj *o) { *o = nano_obj[i]; }
static int nwo(unsigned i, const struct ks_obj *o) { nano_obj[i] = *o; return 0; }
static const struct ks_ops nano_ops = {nr, nw, ok, nro, nwo};

static void hr(uint8_t l, uint8_t p, struct ks_key *o) {
    *o = host_key[l][p];
    if (!ks_key_layer(profile, o, true)) memset(o, 0, sizeof(*o));
}
static int hw(uint8_t l, uint8_t p, const struct ks_key *k) {
    struct ks_key x = *k;
    if (!ks_key_layer(profile, &x, false)) return -ENOTSUP;
    host_key[l][p] = x; return 0;
}
static void hro(unsigned i, struct ks_obj *o) { *o = host_obj[i]; }
static int hwo(unsigned i, const struct ks_obj *o) {
    /* In this fake, first byte 77 marks another keyboard's combo. */
    if (o->len && o->data[0] == 77) return -ENOTSUP;
    host_obj[i] = *o; return 0;
}
static const struct ks_ops host_ops = {hr, hw, ok, hro, hwo};

static struct ks_nano service;
static int cut_after = -1, lossy;
int ks_exchange(const uint8_t *req, size_t size, uint8_t reply[KS_MESSAGE], uint8_t *status) {
    uint8_t m[KS_MESSAGE], other[KS_MESSAGE];
    if (cut_after == 0) return -ETIMEDOUT;
    if (cut_after > 0) cut_after--;
    assert(size <= KS_MESSAGE);
    memcpy(m, req, size); m[1] = 9;
    /* A lost reply means the same request runs again. */
    for (int n = lossy ? 1 + rand() % 3 : 1; n; n--) {
        size_t len = ks_nano_handle(&service, &nano_ops, profile, m, size, KS_OK, reply);
        assert(len >= 4 && len <= KS_MESSAGE && reply[0] == profile && reply[1] == m[0] && reply[2] == 9);
    }
    /* The other keyboard may poll in between. */
    if (lossy) ks_nano_handle(&service, &nano_ops, 3 - profile, (uint8_t[]){KS_INFO, 0}, 2, KS_OK, other);
    *status = reply[3];
    return 0;
}

static struct ks_page work;
static int dongle(void) { return ks_client_pass(profile, &work); }
static int enter(void) { return ks_host_import(&host_ops, profile, &work); }
static int leave(void) { return ks_host_export(&host_ops, profile, &work); }
static void obj(struct ks_obj *o, const char *text) {
    memset(o, 0, sizeof(*o)); o->len = strlen(text); memcpy(o->data, text, o->len);
}
static void check_equal(void) {
    for (unsigned i = 0; i < ks_key_count(profile); i++) {
        uint8_t l, p; struct ks_key a, b;
        ks_nano_addr(profile, i, &l, &p); nr(l, p, &a);
        ks_local_addr(profile, i, &l, &p); hr(l, p, &b);
        assert(same(a, b));
    }
}
static void reset(int who) {
    profile = who;
    memset(flash, 0xa5, sizeof(flash)); /* leftovers of an old image */
    memset(nano_obj, 0, sizeof(nano_obj)); memset(host_obj, 0, sizeof(host_obj));
    for (int l = 0; l < 4; l++) for (int p = 0; p < 77; p++)
        nano_key[l][p] = K(kp, (p >= 61 && l < 3 ? 0 : l * 100) + p);
    for (unsigned i = 0; i < ks_key_count(who); i++) {
        uint8_t l, p, nl, np;
        ks_local_addr(who, i, &l, &p); ks_nano_addr(who, i, &nl, &np);
        host_key[l][p] = nano_key[nl][np];
    }
}

static void velvet(void) {
    reset(KS_VELVET);
    assert(enter() == 0 && leave() == 0); /* no Nano snapshot yet: change nothing */
    host_key[0][5] = K(kp, 555);          /* old standalone-only edit */
    nano_key[1][7] = K(kp, 777);
    obj(&nano_obj[0], "macro from nano"); obj(&host_obj[0], "old host macro");
    obj(&nano_obj[1], "a body long enough to need several radio messages, more than sixty bytes of it");
    assert(dongle() == 1);
    int before = stores;
    assert(dongle() == 0 && stores == before); /* no needless flash wear */
    /* First sync: the Nano wins. */
    assert(enter() == 1); check_equal();
    assert(host_key[0][5].p1 == 5 && !memcmp(host_obj, nano_obj, sizeof(nano_obj)));
    assert(enter() == 0 && leave() == 0);
    /* Standalone edits, including a macro and its deletion. */
    host_key[2][60] = K(mo, 1); host_key[0][0] = K(kp, 42);
    obj(&host_obj[2], "new macro with a body that spans more than one radio message for sure");
    memset(&host_obj[0], 0, sizeof(host_obj[0]));
    assert(leave() == 1 && dongle() == 1);
    assert(same(nano_key[2][60], K(mo, 1)) && nano_key[0][0].p1 == 42);
    assert(!memcmp(host_obj, nano_obj, sizeof(nano_obj)));
    assert(dongle() == 0 && enter() == 1); check_equal();
    /* Edits on both sides: different keys merge, the same key follows the Nano. */
    host_key[0][1] = K(kp, 11); host_key[0][2] = K(kp, 12);
    assert(leave() == 1);
    nano_key[0][2] = K(kp, 99); nano_key[0][3] = K(kp, 98);
    assert(dongle() == 1 && nano_key[0][1].p1 == 11 && nano_key[0][2].p1 == 99);
    assert(enter() == 1 && host_key[0][2].p1 == 99 && host_key[0][3].p1 == 98); check_equal();
    /* An edit undone before the next sync must not be sent. */
    cut_after = 0;
    struct ks_key was = host_key[0][4];
    host_key[0][4] = K(kp, 44);
    assert(leave() == 1 && dongle() < 0 && enter() == 0);
    host_key[0][4] = was;
    assert(leave() == 1); cut_after = -1;
    assert(dongle() == 1 && same(nano_key[0][4], was) && enter() == 1);
    /* The Nano refuses a behavior: the standalone key stays, and is not resent. */
    host_key[1][1] = K(boot, 0);
    assert(leave() == 1 && dongle() == 1 && nano_key[1][1].p1 == 101);
    assert(enter() == 1 && host_key[1][1].id == boot && leave() == 0);
    nano_key[1][1] = K(kp, 5); /* until the Nano key itself changes */
    assert(dongle() == 1 && enter() == 1 && host_key[1][1].p1 == 5);
    /* Another keyboard's combo is neither shown nor overwritten. */
    obj(&nano_obj[5], "\115 pad combo");
    assert(dongle() == 1 && enter() == 1 && host_obj[5].len == 0);
    obj(&host_obj[5], "mine");
    leave(); dongle();
    assert(nano_obj[5].data[0] == 77 && enter() >= 0 && host_obj[5].len == 4);
    nano_key[0][9] = K(kp, 1); /* the marker survives unrelated imports */
    assert(dongle() == 1 && enter() == 1);
    leave(); dongle();
    assert(nano_obj[5].data[0] == 77);
    /* A Nano reset to defaults also reaches standalone mode. */
    for (int l = 0; l < 3; l++) for (int p = 0; p < 61; p++) nano_key[l][p] = K(kp, l * 100 + p);
    memset(nano_obj, 0, sizeof(nano_obj));
    assert(dongle() == 1 && enter() == 1 && host_key[0][0].p1 == 0); check_equal();
}

static void pad(void) {
    reset(KS_PAD);
    for (int l = 0; l < 3; l++) nano_key[l][73] = K(mo, 3);
    host_key[0][12] = K(mo, 1);
    host_key[1][6] = K(rgb, 0); host_key[1][11] = K(boot, 0);
    nano_key[3][67] = nano_key[3][72] = K(none, 0);
    assert(dongle() == 1 && enter() == 1);
    /* Layer numbers convert, and Pad's own controls survive the first sync. */
    assert(same(host_key[0][12], K(mo, 1)) && host_key[1][6].id == rgb && host_key[1][11].id == boot);
    assert(leave() == 0);
    nano_key[2][62] = K(kp, 7); /* a deliberate Velvet-layer difference */
    host_key[0][0] = K(kp, 70); host_key[0][1] = K(kp, 71); host_key[1][2] = K(kp, 72);
    assert(leave() == 1 && dongle() == 1);
    assert(nano_key[0][61].p1 == 70 && nano_key[1][61].p1 == 70 && nano_key[2][61].p1 == 70);
    assert(nano_key[0][62].p1 == 71 && nano_key[1][62].p1 == 71 && nano_key[2][62].p1 == 7);
    assert(nano_key[3][63].p1 == 72 && nano_key[0][0].p1 == 0);
    nano_key[0][64] = K(mo, 3);
    assert(dongle() == 1 && enter() == 1 && same(host_key[0][3], K(mo, 1)));
    uint32_t m;
    assert(ks_mask_to_nano(KS_PAD, 3) == 15 && ks_mask_to_local(KS_PAD, 8, &m) && m == 2);
    assert(ks_mask_to_local(KS_PAD, 0, &m) && m == 0 && !ks_mask_to_local(KS_VELVET, 8, &m));
    assert(ks_pos_to_local(KS_PAD, 60) < 0 && ks_pos_to_local(KS_PAD, 76) == 15 && ks_pos_to_local(KS_VELVET, 61) < 0);
}

/* Random edits, resent requests, lost links and power cuts must converge. */
static void soak(int who) {
    reset(who); lossy = 1;
    for (int round = 0; round < 300; round++) {
        for (int n = rand() % 4; n; n--) {
            uint8_t l, p; unsigned i = rand() % ks_key_count(who);
            ks_local_addr(who, i, &l, &p); host_key[l][p] = K(kp, rand());
            ks_nano_addr(who, rand() % ks_key_count(who), &l, &p); nano_key[l][p] = K(kp, rand());
            char text[KS_OBJ_DATA + 1] = {0};
            unsigned o = rand() % KS_OBJS;
            for (int c = rand() % (ks_cell_size(o) - 1); c >= 0; c--) text[c] = 'a' + rand() % 26;
            obj(rand() % 2 ? &host_obj[o] : &nano_obj[o], text);
        }
        if (rand() % 4 == 0) store_budget = rand() % 2;
        leave(); store_budget = -1;
        if (rand() % 3 == 0) { cut_after = rand() % 150; dongle(); cut_after = -1; }
        if (rand() % 3 == 0) { store_budget = 0; dongle(); store_budget = -1; }
        assert(dongle() >= 0 && dongle() == 0);
        if (rand() % 4 == 0) { store_budget = rand() % 2; enter(); store_budget = -1; }
        assert(enter() >= 0 && enter() == 0);
    }
    /* Whatever an interrupted export lost, the next Nano edit settles. */
    for (unsigned i = 0; i < ks_key_count(who); i++) {
        uint8_t l, p; ks_nano_addr(who, i, &l, &p); nano_key[l][p] = K(kp, 5000 + i);
    }
    for (int i = 0; i < KS_OBJS; i++) obj(&nano_obj[i], i % 2 ? "x" : "final");
    assert(dongle() == 1 && enter() == 1); check_equal();
    assert(!memcmp(host_obj, nano_obj, sizeof(nano_obj)));
    lossy = 0;
}

/* First sync: the Nano's tap dances win, but one it lacks is kept and sent. */
static void dances(void) {
    reset(KS_VELVET);
    unsigned a = KS_FIRST_TAP, b = KS_OBJS - 1;
    obj(&nano_obj[a], "nano dance"); obj(&host_obj[a], "host dance");
    obj(&host_obj[b], "a host dance at the full fifty-eight byte size of one cell!");
    host_obj[b].len = ks_cell_size(b) - 1;
    memset(host_obj[b].data + host_obj[b].len, 0, KS_OBJ_DATA - host_obj[b].len);
    obj(&host_obj[0], "host macro");
    assert(dongle() == 1 && enter() == 1);
    assert(!memcmp(&host_obj[a], &nano_obj[a], sizeof(host_obj[a])));
    assert(host_obj[b].len && !host_obj[0].len && !nano_obj[b].len);
    assert(leave() == 1 && dongle() == 1);
    assert(!memcmp(&host_obj[b], &nano_obj[b], sizeof(host_obj[b])));
    assert(enter() == 1 && leave() == 0);
    memset(&host_obj[b], 0, sizeof(host_obj[b])); /* deleting works both ways */
    assert(leave() == 1 && dongle() == 1 && !nano_obj[b].len && enter() == 1);
    memset(&nano_obj[a], 0, sizeof(nano_obj[a]));
    assert(dongle() == 1 && enter() == 1 && !host_obj[a].len);
    size_t end = 0;
    for (unsigned o = 0; o < KS_OBJS; o++) { assert(ks_cell_at(o) == end); end += ks_cell_size(o); }
    assert(end == KS_CELLS);
}

static bool widen(struct ks_key *k) { k->id = 0xabcd; if (k->p1 == 9) return false; return true; }
static void macros(void) {
    uint8_t out[64];
    const uint8_t in[] = {1, 3, 5, 0x84, 1, 0, 4, 0xe8, 7, 5, 2, 4, 0x85, 1, 5, 2, 0};
    int n = ks_macro_convert(in, sizeof(in), out, sizeof(out), widen);
    const uint8_t want[] = {1, 3, 0xcd, 0xd7, 2, 0x84, 1, 0, 4, 0xe8, 7, 5, 2, 4, 0x85, 1, 0xcd, 0xd7, 2, 2, 0};
    assert(n == sizeof(want) && !memcmp(out, want, n));
    assert(ks_macro_convert(in, sizeof(in), out, 20, widen) == -1);
    assert(ks_macro_convert((uint8_t[]){1, 3, 5, 9, 0}, 5, out, 64, widen) == -1);
    assert(ks_macro_convert((uint8_t[]){2}, 1, out, 64, widen) == -1);
    assert(ks_macro_convert(in, 0, out, 64, widen) == 0);
    for (int i = 0; i < 200000; i++) { /* damaged data must stay in bounds */
        uint8_t junk[40]; size_t size = rand() % sizeof(junk);
        for (size_t j = 0; j < size; j++) junk[j] = rand() % 3 ? rand() % 7 : rand();
        if (size) junk[0] = 1;
        assert(ks_macro_convert(junk, size, out, sizeof(out), widen) <= (int)sizeof(out));
    }
}
static void hostile(void) {
    reset(KS_VELVET);
    for (int i = 0; i < 200000; i++) {
        uint8_t m[KS_MESSAGE], r[KS_MESSAGE];
        for (int j = 0; j < KS_MESSAGE; j++) m[j] = rand();
        m[0] %= 8; if (rand() % 2) m[2] %= KS_OBJS;
        assert(ks_nano_handle(&service, &nano_ops, rand() % 4, m, rand() % 26, rand() % 3, r) <= KS_MESSAGE);
    }
}
int main(void) {
    kp = ks_name_id("key_press"); mo = ks_name_id("momentary_layer"); none = ks_name_id("none");
    rgb = ks_name_id("rgb_ug"); boot = ks_name_id("bootload");
    velvet(); pad(); dances(); soak(KS_VELVET); soak(KS_PAD); macros(); hostile();
    puts("Keymap sync: first import, two-way edits, conflicts, refusals, Pad layers, loss and power cuts passed");
}
