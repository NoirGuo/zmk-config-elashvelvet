/* SPDX-License-Identifier: MIT
 * Tap dance records for ks_local.c; tests/test_dance.c runs the same code. */
#pragma once

/* Tap dance: number(4), bindings for one, two and three taps(10 each), name.
 * Keys refer to the number, so it is the same everywhere. The object index is
 * the storage slot, which also stays the same everywhere. */
static struct zmk_custom_setting_keyspace *dances(void) {
    return zmk_custom_settings_keyspace_find_for_key(ZMK_RUNTIME_TAPDANCE_SUBSYSTEM_ID,
                                                     ZMK_RUNTIME_TAPDANCE_KEY_PREFIX);
}
/* 1: used, 0: free, negative: unreadable. */
static int dance_number(struct zmk_custom_setting_keyspace *ks, unsigned slot, uint32_t *number) {
    if (!ks->slots[slot].in_use) return 0;
    const char *key = zmk_custom_setting_public_key(&ks->slots[slot].setting);
    char *end;
    if (!key || strlen(key) < sizeof(ZMK_RUNTIME_TAPDANCE_KEY_PREFIX)) return -EINVAL;
    *number = strtoul(key + sizeof(ZMK_RUNTIME_TAPDANCE_KEY_PREFIX) - 1, &end, 10);
    return *end ? -EINVAL : 1;
}
static void read_dance(unsigned slot, struct ks_obj *out) {
    struct zmk_custom_setting_keyspace *ks = dances();
    struct zmk_runtime_tapdance_config c;
    char name[KS_TAP_NAME + 1];
    uint32_t number;
    int used = ks ? dance_number(ks, slot, &number) : -ENODEV;
    if (!used) return;
    if (used < 0 || zmk_runtime_tapdance_read(number, &c) < 0 ||
        zmk_runtime_tapdance_name(number, name, sizeof(name), NULL) < 0) goto unsync;
    const struct zmk_custom_setting_behavior_value *taps[] = {&c.single_binding, &c.double_binding,
                                                              &c.triple_binding};
    memcpy(out->data, &number, 4);
    for (unsigned i = 0; i < 3; i++) {
        struct ks_key key = {.id = taps[i]->behavior_id, .p1 = taps[i]->param1, .p2 = taps[i]->param2};
        if (key.id && !step_to_nano(&key)) goto unsync;
        memcpy(out->data + 4 + 10 * i, &key, sizeof(key));
    }
    size_t len = strlen(name);
    memcpy(out->data + KS_TAP_FIXED, name, len);
    out->len = KS_TAP_FIXED + len;
    return;
unsync:
    memset(out->data, 0, sizeof(out->data));
    out->len = KS_UNSYNC;
}
/* New tap dances must never reuse a synced number. */
static int reserve_number(uint32_t number) {
    struct zmk_custom_setting_value next;
    int err = zmk_custom_setting_read_by_key(ZMK_RUNTIME_TAPDANCE_SUBSYSTEM_ID,
                                             ZMK_RUNTIME_TAPDANCE_NEXT_ID_KEY, &next);
    if (err < 0) return err;
    if (next.type != ZMK_CUSTOM_SETTING_VALUE_TYPE_INT32) return -EINVAL;
    if (next.int32_value > (int32_t)number) return 0;
    next = ZMK_CUSTOM_SETTING_VALUE_INT32(number + 1);
    return zmk_custom_setting_write_by_key(ZMK_RUNTIME_TAPDANCE_SUBSYSTEM_ID,
                                           ZMK_RUNTIME_TAPDANCE_NEXT_ID_KEY, &next,
                                           ZMK_CUSTOM_SETTING_WRITE_MODE_PERSIST);
}
static int write_dance(unsigned slot, const struct ks_obj *in) {
    struct zmk_custom_setting_keyspace *ks = dances();
    uint32_t old, other, number;
    if (!ks) return -ENODEV;
    int used = dance_number(ks, slot, &old);
    if (used < 0) return used;
    if (!in->len) return used ? zmk_runtime_tapdance_delete(old, true) : 0;
    if (in->len <= KS_TAP_FIXED || in->len > KS_TAP_FIXED + KS_TAP_NAME) return -EINVAL;
    memcpy(&number, in->data, 4);
    if (number > 1000000) return -EINVAL; /* leaves room for the holders below */
    int err = reserve_number(number);
    if (err < 0) return err;

    /* The module's stored form: version, name length, name, 3 x (id, p1, p2). */
    struct zmk_custom_setting_value v = {.type = ZMK_CUSTOM_SETTING_VALUE_TYPE_BYTES};
    struct zmk_runtime_tapdance_config c;
    struct zmk_custom_setting_behavior_value taps[3] = {0};
    BUILD_ASSERT(sizeof(taps) == 36 && sizeof(c) == sizeof(taps));
    size_t len = in->len - KS_TAP_FIXED;
    for (unsigned i = 0; i < 3; i++) {
        struct ks_key key;
        memcpy(&key, in->data + 4 + 10 * i, sizeof(key));
        if (!key.id) continue;
        if (!step_to_local(&key)) return -ENOTSUP;
        struct zmk_behavior_binding b = {
            .behavior_dev = zmk_behavior_find_behavior_name_from_local_id(key.id),
            .param1 = key.p1, .param2 = key.p2};
        if (zmk_runtime_tapdance_is_behavior(b.behavior_dev) || zmk_behavior_validate_binding(&b) < 0)
            return -ENOTSUP;
        taps[i] = (struct zmk_custom_setting_behavior_value){key.id, key.p1, key.p2};
    }
    memcpy(&c, taps, sizeof(c));
    v.size = 38 + len;
    v.bytes_value[0] = 4;
    v.bytes_value[1] = len;
    memcpy(v.bytes_value + 2, in->data + KS_TAP_FIXED, len);
    memcpy(v.bytes_value + 2 + len, taps, sizeof(taps));

    if (used && old == number) {
        /* Also checks that no earlier tap is empty. */
        err = zmk_runtime_tapdance_write(number, &c, false);
        return err < 0 ? err : zmk_custom_setting_write(&ks->slots[slot].setting, &v,
                                                        ZMK_CUSTOM_SETTING_WRITE_MODE_PERSIST);
    }
    unsigned free_below = 0;
    for (unsigned s = 0; s < KS_TAPS; s++) {
        int busy = dance_number(ks, s, &other);
        if (s < slot && !busy) free_below++;
        if (s == slot || busy <= 0 || other != number) continue;
        /* Both sides made a new one with this number: the Nano's stays. */
        if (KS_PROFILE == KS_NANO) return -EEXIST;
        if ((err = zmk_runtime_tapdance_delete(number, true)) < 0) return err;
    }
    char key[sizeof(ZMK_RUNTIME_TAPDANCE_KEY_PREFIX) + 10];
    /* Never lose the old one to a full pool. */
    if (zmk_runtime_tapdance_pool_used() + v.size + sizeof(key) + free_below * (sizeof(key) + 1) >
        zmk_runtime_tapdance_pool_total()) return -ENOSPC;
    if (used && (err = zmk_runtime_tapdance_delete(old, true)) < 0) return err;
    /* Creation takes the lowest free slot, so hold the lower ones briefly. */
    const struct zmk_custom_setting_value hold = {.type = ZMK_CUSTOM_SETTING_VALUE_TYPE_BYTES, .size = 1};
    uint32_t held = 0;
    for (unsigned s = 0; s < slot; s++) {
        if (ks->slots[s].in_use) continue;
        snprintf(key, sizeof(key), ZMK_RUNTIME_TAPDANCE_KEY_PREFIX "%u", 2000000000u + s);
        if (zmk_custom_setting_keyspace_create(ks, key, &hold, ZMK_CUSTOM_SETTING_WRITE_MODE_MEMORY, NULL) >= 0)
            held |= BIT(s);
    }
    const struct zmk_custom_setting *made = NULL;
    snprintf(key, sizeof(key), ZMK_RUNTIME_TAPDANCE_KEY_PREFIX "%u", (unsigned)number);
    err = zmk_custom_setting_keyspace_create(ks, key, &v, ZMK_CUSTOM_SETTING_WRITE_MODE_PERSIST, &made);
    for (unsigned s = 0; s < slot; s++)
        if (held & BIT(s)) (void)zmk_runtime_tapdance_delete(2000000000u + s, true);
    if (err < 0) return err;
    struct zmk_runtime_tapdance_config check;
    err = made != &ks->slots[slot].setting ? -EIO : zmk_runtime_tapdance_read(number, &check);
    if (err < 0) (void)zmk_runtime_tapdance_delete(number, true);
    return err;
}
