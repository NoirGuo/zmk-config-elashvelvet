/* SPDX-License-Identifier: MIT
 * Runs ks_dance.h against a small model of the module's storage: entries take
 * the lowest free slot, and numbers come from a persisted counter. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include "../ks_core.h"
#ifndef KS_PROFILE
#define KS_PROFILE test_profile
#endif
#define BIT(n) (1u << (n))
#define BUILD_ASSERT(x) _Static_assert(x, "build")
#define ZMK_RUNTIME_TAPDANCE_SUBSYSTEM_ID "cormoran__runtime_tapdance"
#define ZMK_RUNTIME_TAPDANCE_KEY_PREFIX "tapdance/"
#define ZMK_RUNTIME_TAPDANCE_NEXT_ID_KEY "next_id"
enum { ZMK_CUSTOM_SETTING_VALUE_TYPE_BYTES, ZMK_CUSTOM_SETTING_VALUE_TYPE_INT32 };
enum { ZMK_CUSTOM_SETTING_WRITE_MODE_MEMORY, ZMK_CUSTOM_SETTING_WRITE_MODE_PERSIST };
struct zmk_custom_setting_value { int type; size_t size; int32_t int32_value; uint8_t bytes_value[64]; };
#define ZMK_CUSTOM_SETTING_VALUE_INT32(v) \
    ((struct zmk_custom_setting_value){.type = ZMK_CUSTOM_SETTING_VALUE_TYPE_INT32, .int32_value = (v)})
struct zmk_custom_setting { char key[21]; struct zmk_custom_setting_value v; bool saved; };
struct slot { bool in_use; struct zmk_custom_setting setting; };
struct zmk_custom_setting_keyspace { struct slot *slots; };
struct zmk_custom_setting_behavior_value { uint32_t behavior_id, param1, param2; };
struct zmk_runtime_tapdance_config { struct zmk_custom_setting_behavior_value single_binding, double_binding, triple_binding; };
struct zmk_behavior_binding { const char *behavior_dev; uint32_t param1, param2; };

static int test_profile;
static struct slot slots[KS_TAPS];
static struct zmk_custom_setting_keyspace space = {slots};
static int32_t next_id;
static size_t pool = 1024;

static struct zmk_custom_setting_keyspace *zmk_custom_settings_keyspace_find_for_key(const char *s, const char *k) {
    (void)s; (void)k; return &space;
}
static const char *zmk_custom_setting_public_key(const struct zmk_custom_setting *s) { return s->key; }
static struct zmk_custom_setting *find(uint32_t n) {
    char key[21];
    snprintf(key, sizeof(key), "tapdance/%u", n);
    for (int i = 0; i < KS_TAPS; i++)
        if (slots[i].in_use && !strcmp(slots[i].setting.key, key)) return &slots[i].setting;
    return NULL;
}
static size_t zmk_runtime_tapdance_pool_total(void) { return pool; }
static size_t zmk_runtime_tapdance_pool_used(void) {
    size_t n = 0;
    for (int i = 0; i < KS_TAPS; i++)
        if (slots[i].in_use) n += strlen(slots[i].setting.key) + 1 + slots[i].setting.v.size;
    return n;
}
static int zmk_custom_setting_keyspace_create(struct zmk_custom_setting_keyspace *ks, const char *key,
        const struct zmk_custom_setting_value *v, int mode, const struct zmk_custom_setting **out) {
    (void)ks;
    assert(strlen(key) < 21);
    if (find(strtoul(key + 9, NULL, 10))) return -EEXIST;
    if (zmk_runtime_tapdance_pool_used() + strlen(key) + 1 + v->size > pool) return -ENOSPC;
    for (int i = 0; i < KS_TAPS; i++) {
        if (slots[i].in_use) continue;
        slots[i].in_use = true;
        strcpy(slots[i].setting.key, key);
        slots[i].setting.v = *v;
        slots[i].setting.saved = mode == ZMK_CUSTOM_SETTING_WRITE_MODE_PERSIST;
        if (out) *out = &slots[i].setting;
        return 0;
    }
    return -ENOSPC;
}
static int zmk_runtime_tapdance_delete(uint32_t n, bool persist) {
    (void)persist;
    struct zmk_custom_setting *s = find(n);
    if (!s) return -ENOENT;
    for (int i = 0; i < KS_TAPS; i++) if (&slots[i].setting == s) memset(&slots[i], 0, sizeof(slots[i]));
    return 0;
}
static int zmk_custom_setting_read_by_key(const char *s, const char *k, struct zmk_custom_setting_value *v) {
    (void)s; assert(!strcmp(k, "next_id")); *v = ZMK_CUSTOM_SETTING_VALUE_INT32(next_id); return 0;
}
static int zmk_custom_setting_write_by_key(const char *s, const char *k,
                                           const struct zmk_custom_setting_value *v, int mode) {
    (void)s; (void)k; assert(mode == ZMK_CUSTOM_SETTING_WRITE_MODE_PERSIST); next_id = v->int32_value; return 0;
}
static int zmk_custom_setting_write(const struct zmk_custom_setting *s, const struct zmk_custom_setting_value *v, int mode) {
    struct zmk_custom_setting *w = (void *)s;
    w->v = *v; w->saved = mode == ZMK_CUSTOM_SETTING_WRITE_MODE_PERSIST; return 0;
}
static int valid(const struct zmk_runtime_tapdance_config *c) {
    return (!c->single_binding.behavior_id && (c->double_binding.behavior_id || c->triple_binding.behavior_id)) ||
           (c->triple_binding.behavior_id && !c->double_binding.behavior_id) ? -EINVAL : 0;
}
static int zmk_runtime_tapdance_read(uint32_t n, struct zmk_runtime_tapdance_config *c) {
    struct zmk_custom_setting *s = find(n);
    if (!s) return -ENOENT;
    const uint8_t *b = s->v.bytes_value;
    if (b[0] != 4 || !b[1] || b[1] > 24 || s->v.size != 38u + b[1]) return -EINVAL;
    memcpy(c, b + 2 + b[1], 36);
    return valid(c);
}
static int zmk_runtime_tapdance_name(uint32_t n, char *name, size_t cap, bool *unsaved) {
    (void)unsaved;
    struct zmk_custom_setting *s = find(n);
    if (!s || cap <= s->v.bytes_value[1]) return -EINVAL;
    memcpy(name, s->v.bytes_value + 2, s->v.bytes_value[1]);
    name[s->v.bytes_value[1]] = 0;
    return 0;
}
static int zmk_runtime_tapdance_write(uint32_t n, const struct zmk_runtime_tapdance_config *c, bool persist) {
    (void)persist; return find(n) ? valid(c) : -ENOENT;
}
/* Behavior numbers differ per device by 1000; number 13 does not exist here. */
static bool step_to_nano(struct ks_key *k) { k->id -= 1000; return true; }
static bool step_to_local(struct ks_key *k) { if (k->id == 13) return false; k->id += 1000; return true; }
static const char *zmk_behavior_find_behavior_name_from_local_id(uint16_t id) { return id == 1077 ? "dance" : "key"; }
static bool zmk_runtime_tapdance_is_behavior(const char *n) { return !strcmp(n, "dance"); }
static int zmk_behavior_validate_binding(const struct zmk_behavior_binding *b) { return b->param1 == 666 ? -EINVAL : 0; }

#include "../ks_dance.h"

static struct ks_obj make(uint32_t number, uint16_t id, uint32_t p1, const char *name) {
    struct ks_obj o = {.len = KS_TAP_FIXED + strlen(name)};
    struct ks_key k = {id, p1, 0};
    memcpy(o.data, &number, 4); memcpy(o.data + 4, &k, 10);
    memcpy(o.data + KS_TAP_FIXED, name, strlen(name));
    return o;
}
static void expect(unsigned slot, struct ks_obj want) {
    struct ks_obj got = {0};
    read_dance(slot, &got);
    assert(!memcmp(&got, &want, sizeof(got)));
    if (want.len) assert(slots[slot].setting.saved);
}
static unsigned used(void) { unsigned n = 0; for (int i = 0; i < KS_TAPS; i++) n += slots[i].in_use; return n; }

int main(void) {
    const struct ks_obj none = {0};
    struct ks_obj a = make(7, 5, 4, "A"), b = make(3, 6, 9, "twenty-four characters!!"), c = make(9, 5, 1, "C");
    for (test_profile = 0; test_profile < 3; test_profile++) {
        memset(slots, 0, sizeof(slots)); next_id = 0;
        /* A record lands in its own slot with its own number, leaving no holders. */
        assert(!write_dance(5, &a) && !write_dance(2, &b) && used() == 2 && next_id == 8);
        expect(5, a); expect(2, b); expect(0, none);
        struct ks_obj edit = make(7, 5, 44, "Renamed");
        assert(!write_dance(5, &edit)); expect(5, edit);
        assert(!write_dance(5, &c) && next_id == 10); expect(5, c); /* replaced */
        /* Unknown behavior, bad parameter, nested dance, gap: old entry stays. */
        struct ks_obj bad[] = {make(9, 13, 0, "x"), make(9, 5, 666, "x"), make(9, 77, 0, "x"), make(20, 13, 0, "x")};
        for (int i = 0; i < 4; i++) { assert(write_dance(5, &bad[i]) == -ENOTSUP); expect(5, c); }
        struct ks_obj gap = make(9, 0, 0, "x"); gap.data[14] = 5;
        assert(write_dance(5, &gap) < 0); expect(5, c);
        struct ks_obj noname = make(9, 5, 0, "");
        assert(write_dance(5, &noname) == -EINVAL);
        /* The same number in two slots: the Nano's record is the one that stays. */
        struct ks_obj clash = make(3, 5, 2, "clash");
        if (test_profile == KS_NANO) { assert(write_dance(0, &clash) == -EEXIST); expect(2, b); }
        else { assert(!write_dance(0, &clash)); expect(0, clash); expect(2, none); }
        assert(!write_dance(5, &none) && !write_dance(5, &none)); expect(5, none);
        /* A new entry without any taps yet is still a record. */
        struct ks_obj empty = make(30, 0, 0, "new");
        assert(!write_dance(15, &empty)); expect(15, empty);
        /* A full pool must not cost the old entry. */
        size_t room = pool; pool = zmk_runtime_tapdance_pool_used() + 10;
        struct ks_obj other = make(31, 5, 0, "other");
        assert(write_dance(15, &other) == -ENOSPC); expect(15, empty);
        pool = room;
        /* All sixteen fit. */
        for (int i = 0; i < KS_TAPS; i++) assert(!write_dance(i, &none));
        for (int i = 0; i < KS_TAPS; i++) { a = make(100 + i, 5, i, "Tapdance"); assert(!write_dance(i, &a)); expect(i, a); }
        a = make(7, 5, 4, "A");
    }
    puts("Tap dance records: slots, numbers, edits, refusals, clashes and a full pool passed");
}
