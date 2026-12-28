/* SPDX-License-Identifier: MIT
 * Live keymap, runtime macros and runtime combos in the Nano's terms.
 * Low-priority work queue only: the scratch buffers are shared. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/iterable_sections.h>
#include <zephyr/sys/util.h>
#include <drivers/behavior.h>
#include <dt-bindings/zmk/bt.h>
#include <zmk/behavior.h>
#include <zmk/keymap.h>
#include <cormoran/runtime_combo/runtime_combo.h>
#include <cormoran/runtime_tapdance/runtime_tapdance.h>
#include <cormoran/zmk/custom_settings.h>
#include <cormoran/zmk/runtime_macro.h>
#include "ks_local.h"

BUILD_ASSERT(CONFIG_ZMK_RUNTIME_MACRO_COUNT >= KS_MACROS && CONFIG_ZMK_RUNTIME_COMBO_MAX_COMBOS >= KS_COMBOS);
BUILD_ASSERT(CONFIG_ZMK_RUNTIME_TAPDANCE_MAX_TAPDANCES == KS_TAPS &&
             CONFIG_ZMK_RUNTIME_TAPDANCE_NAME_MAX_LEN == KS_TAP_NAME);
BUILD_ASSERT(CONFIG_ZMK_RUNTIME_MACRO_NAME_MAX_LEN == KS_MACRO_NAME);
BUILD_ASSERT(CONFIG_ZMK_RUNTIME_MACRO_MAX_BYTES >= KS_MACRO_BODY);
BUILD_ASSERT(CONFIG_ZMK_RUNTIME_COMBO_MAX_POSITIONS_PER_COMBO >= KS_COMBO_POSITIONS);

uint32_t ks_diag[KS_D_COUNT];
static uint8_t raw[CONFIG_ZMK_RUNTIME_MACRO_MAX_BYTES];

static const char *find_name(uint16_t id) {
    STRUCT_SECTION_FOREACH(zmk_behavior_ref, ref) {
        if (ks_name_id(ref->device->name) == id) return ref->device->name;
    }
    return NULL;
}
/* These fail for a behavior or layer the other side does not have. */
static bool bind_to_nano(const struct zmk_behavior_binding *b, struct ks_key *key) {
    if (!b->behavior_dev) return false;
    *key = (struct ks_key){.id = ks_name_id(b->behavior_dev), .p1 = b->param1, .p2 = b->param2};
    return ks_key_layer(KS_PROFILE, key, true);
}
static bool bind_to_local(const struct ks_key *in, struct zmk_behavior_binding *b) {
    struct ks_key key = *in;
    const char *name = find_name(key.id);
    if (!name || !ks_key_layer(KS_PROFILE, &key, false)) return false;
    *b = (struct zmk_behavior_binding){.behavior_dev = name, .param1 = key.p1, .param2 = key.p2};
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS_IN_BINDINGS)
    b->local_id = zmk_behavior_get_local_id(name);
#endif
    return true;
}
static bool step_to_nano(struct ks_key *key) {
    struct zmk_behavior_binding b = {
        .behavior_dev = zmk_behavior_find_behavior_name_from_local_id(key->id),
        .param1 = key->p1, .param2 = key->p2};
    return bind_to_nano(&b, key);
}
static bool step_to_local(struct ks_key *key) {
    struct zmk_behavior_binding b;
    if (!bind_to_local(key, &b)) return false;
    uint16_t id = zmk_behavior_get_local_id(b.behavior_dev);
    if (id == UINT16_MAX) return false;
    *key = (struct ks_key){.id = id, .p1 = b.param1, .p2 = b.param2};
    return true;
}

static void read_key(uint8_t layer, uint8_t pos, struct ks_key *out) {
    const struct zmk_behavior_binding *b = zmk_keymap_get_layer_binding_at_idx(layer, pos);
    if (!b || !bind_to_nano(b, out)) memset(out, 0, sizeof(*out));
}
static int write_key(uint8_t layer, uint8_t pos, const struct ks_key *key) {
    struct zmk_behavior_binding b;
    struct ks_key now;
    if (!bind_to_local(key, &b)) return -ENOTSUP;
    read_key(layer, pos, &now);
    if (!memcmp(&now, key, sizeof(now))) return 0;
#if KS_PROFILE == 0
    /* Studio's hook on the Nano runs these at once instead of storing them. */
    if (!strcmp(b.behavior_dev, "bootload") ||
        (!strcmp(b.behavior_dev, "bluetooth") && b.param1 == BT_CLR_ALL_CMD)) return -EPERM;
#endif
    int err = zmk_behavior_validate_binding(&b);
    return err < 0 ? err : zmk_keymap_set_layer_binding_at_idx(layer, pos, b);
}
static int save_keys(void) {
    return zmk_keymap_check_unsaved_changes() ? zmk_keymap_save_changes() : 0;
}

/* Macro: name length, name, body. */
static void read_macro(unsigned slot, struct ks_obj *out) {
    char name[KS_MACRO_NAME + 1];
    size_t size = 0;
    if (zmk_runtime_macro_name_for_slot(slot, name, sizeof(name)) < 0) return;
    size_t len = strlen(name);
    int n = zmk_runtime_macro_read(name, raw, sizeof(raw), &size);
    if (n >= 0) n = ks_macro_convert(raw, size, out->data + 1 + len, KS_MACRO_BODY, step_to_nano);
    if (n < 0) { memset(out->data, 0, sizeof(out->data)); out->len = KS_UNSYNC; return; }
    if (!n) return; /* a discarded, never saved macro is left behind empty */
    out->data[0] = len;
    memcpy(out->data + 1, name, len);
    memset(out->data + 1 + len + n, 0, sizeof(out->data) - 1 - len - n);
    out->len = 1 + len + n;
}
/* Keys refer to macros by slot number, and new macros take the lowest free
 * slot, so hold lower free slots with temporary unsaved entries. */
static int write_macro(unsigned slot, const struct ks_obj *in) {
    char old[KS_MACRO_NAME + 1], name[KS_MACRO_NAME + 1] = {0}, hold[4];
    bool used = zmk_runtime_macro_name_for_slot(slot, old, sizeof(old)) >= 0;
    if (!in->len) return used ? zmk_runtime_macro_delete(old) : 0;
    size_t len = in->data[0];
    if (!len || len > KS_MACRO_NAME || 1 + len > in->len) return -EINVAL;
    memcpy(name, in->data + 1, len);
    int size = ks_macro_convert(in->data + 1 + len, in->len - 1 - len, raw, sizeof(raw), step_to_local);
    if (size < 0) return -ENOTSUP;
    if (!size) return -EINVAL;
    int err = zmk_runtime_macro_validate_encoded(raw, size);
    if (err < 0) return err;
    if (used && !strcmp(old, name))
        return zmk_runtime_macro_write(name, raw, size, ZMK_CUSTOM_SETTING_WRITE_MODE_PERSIST);
    /* Never lose the old macro to a full pool: key prefix, NULs, held slots. */
    if (zmk_runtime_macro_pool_used() + len + size + 7 + KS_MACROS * 12 > zmk_runtime_macro_pool_total())
        return -ENOSPC;
    if (used && (err = zmk_runtime_macro_delete(old)) < 0) return err;
    err = zmk_runtime_macro_delete(name); /* same name in another slot */
    if (err < 0 && err != -ENOENT) return err;
    uint32_t got = UINT32_MAX;
    unsigned held = 0;
    for (unsigned s = 0; s < slot; s++) {
        if (zmk_runtime_macro_name_for_slot(s, old, sizeof(old)) >= 0) continue;
        snprintf(hold, sizeof(hold), "~%u", s);
        if (zmk_runtime_macro_create(hold, NULL, 0, ZMK_CUSTOM_SETTING_WRITE_MODE_MEMORY, NULL) >= 0)
            held |= BIT(s);
    }
    err = zmk_runtime_macro_create(name, raw, size, ZMK_CUSTOM_SETTING_WRITE_MODE_PERSIST, &got);
    for (unsigned s = 0; s < slot; s++) {
        if (!(held & BIT(s))) continue;
        snprintf(hold, sizeof(hold), "~%u", s);
        (void)zmk_runtime_macro_delete(hold);
    }
    if (err >= 0 && got != slot) { (void)zmk_runtime_macro_delete(name); err = -EIO; }
    return err;
}

/* Combo: flags, layers(4), timeout(2), idle(2), binding(10), count, positions, name. */
static bool pack_combo(const struct zmk_runtime_combo_config *c, struct ks_obj *out) {
    struct ks_key key;
    if (c->key_position_len > KS_COMBO_POSITIONS || !bind_to_nano(&c->behavior, &key)) return false;
    uint8_t *d = out->data;
    uint32_t mask = ks_mask_to_nano(KS_PROFILE, c->layer_mask);
    d[0] = (c->enabled ? 1 : 0) | c->slow_release_override << 1;
    memcpy(d + 1, &mask, 4);
    memcpy(d + 5, &c->timeout_ms, 2);
    memcpy(d + 7, &c->require_prior_idle_ms, 2);
    memcpy(d + 9, &key, sizeof(key));
    d[19] = c->key_position_len;
    for (unsigned i = 0; i < c->key_position_len; i++) {
        int pos = ks_pos_to_nano(KS_PROFILE, c->key_positions[i]);
        if (pos < 0) return false;
        d[20 + i] = pos;
    }
    return true;
}
static void read_combo(unsigned slot, struct ks_obj *out) {
    struct zmk_runtime_combo_config c = {0};
    char name[KS_COMBO_NAME + 1] = {0};
    int err = zmk_runtime_combo_read(slot, &c);
    if (err == -ENOENT || (!err && !c.key_position_len)) return;
    if (err || !pack_combo(&c, out)) {
        memset(out->data, 0, sizeof(out->data));
        out->len = KS_UNSYNC;
        return;
    }
    if (zmk_runtime_combo_read_name(slot, name, sizeof(name)) < 0) name[0] = 0;
    size_t len = strlen(name);
    memcpy(out->data + 20 + c.key_position_len, name, len);
    out->len = 20 + c.key_position_len + len;
}
static int write_combo(unsigned slot, const struct ks_obj *in) {
    struct zmk_runtime_combo_config c = {0};
    char name[KS_COMBO_NAME + 1] = {0};
    const uint8_t *d = in->data;
    int err;
    if (!in->len) {
        err = zmk_runtime_combo_read(slot, &c);
        if (err == -ENOENT || (!err && !c.key_position_len)) return 0;
        err = zmk_runtime_combo_reset(slot);
        return err < 0 ? err : zmk_runtime_combo_write_name(slot, "", true);
    }
    if (in->len < 22 || d[19] < 2 || d[19] > KS_COMBO_POSITIONS || in->len < 20 + d[19] ||
        in->len - 20 - d[19] > KS_COMBO_NAME || (d[0] >> 1) > ZMK_RUNTIME_COMBO_SLOW_RELEASE_OFF)
        return -EINVAL;
    struct ks_key key;
    uint32_t mask;
    memcpy(&mask, d + 1, 4);
    memcpy(&c.timeout_ms, d + 5, 2);
    memcpy(&c.require_prior_idle_ms, d + 7, 2);
    memcpy(&key, d + 9, sizeof(key));
    c.enabled = d[0] & 1;
    c.slow_release_override = d[0] >> 1;
    c.key_position_len = d[19];
    if (!ks_mask_to_local(KS_PROFILE, mask, &c.layer_mask) || !bind_to_local(&key, &c.behavior))
        return -ENOTSUP;
    for (unsigned i = 0; i < d[19]; i++) {
        c.key_positions[i] = ks_pos_to_local(KS_PROFILE, d[20 + i]);
        if (c.key_positions[i] < 0) return -ENOTSUP;
    }
    memcpy(name, d + 20 + d[19], in->len - 20 - d[19]);
    err = zmk_runtime_combo_write(slot, &c, true);
    return err < 0 ? err : zmk_runtime_combo_write_name(slot, name, true);
}

/* Global tuning: timeout(2), idle(2), slow release, macro tap time(4), tap dance timeout(2). */
static void read_globals(struct ks_obj *out) {
    struct zmk_runtime_combo_global_settings g;
    struct zmk_custom_setting_value v;
    if (zmk_runtime_combo_read_global_settings(&g) < 0 ||
        zmk_custom_setting_read_by_key(ZMK_RUNTIME_MACRO_SUBSYSTEM_ID, ZMK_RUNTIME_MACRO_TAP_MS_KEY, &v) < 0 ||
        v.type != ZMK_CUSTOM_SETTING_VALUE_TYPE_INT32) { out->len = KS_UNSYNC; return; }
    memcpy(out->data, &g.timeout_ms, 2);
    memcpy(out->data + 2, &g.require_prior_idle_ms, 2);
    out->data[4] = g.slow_release;
    memcpy(out->data + 5, &v.int32_value, 4);
    uint16_t dance = zmk_runtime_tapdance_timeout_ms();
    memcpy(out->data + 9, &dance, 2);
    out->len = KS_GLOBAL_DATA;
}
static int write_globals(const struct ks_obj *in) {
    uint16_t timeout, idle, dance;
    int32_t tap;
    if (in->len != KS_GLOBAL_DATA) return -EINVAL;
    memcpy(&timeout, in->data, 2);
    memcpy(&idle, in->data + 2, 2);
    memcpy(&tap, in->data + 5, 4);
    memcpy(&dance, in->data + 9, 2);
    int err = zmk_runtime_combo_write_timeout_ms(timeout, true);
    if (err >= 0) err = zmk_runtime_combo_write_require_prior_idle_ms(idle, true);
    if (err >= 0) err = zmk_runtime_combo_write_slow_release(in->data[4] != 0, true);
    if (err >= 0) err = zmk_runtime_tapdance_set_timeout_ms(dance, true);
    if (err < 0) return err;
    struct zmk_custom_setting_value v = ZMK_CUSTOM_SETTING_VALUE_INT32(tap);
    return zmk_custom_setting_write_by_key(ZMK_RUNTIME_MACRO_SUBSYSTEM_ID, ZMK_RUNTIME_MACRO_TAP_MS_KEY,
                                           &v, ZMK_CUSTOM_SETTING_WRITE_MODE_PERSIST);
}

#include "ks_dance.h"

static void read_obj(unsigned obj, struct ks_obj *out) {
    memset(out, 0, sizeof(*out));
    if (obj < KS_MACROS) read_macro(obj, out);
    else if (obj < KS_GLOBALS) read_combo(obj - KS_MACROS, out);
    else if (obj == KS_GLOBALS) read_globals(out);
    else read_dance(obj - KS_FIRST_TAP, out);
}
static struct ks_obj current;
static int write_obj(unsigned obj, const struct ks_obj *in) {
    read_obj(obj, &current);
    if (!memcmp(&current, in, sizeof(current))) return 0; /* spare the flash */
    if (obj < KS_MACROS) return write_macro(obj, in);
    if (obj < KS_GLOBALS) return write_combo(obj - KS_MACROS, in);
    return obj == KS_GLOBALS ? write_globals(in) : write_dance(obj - KS_FIRST_TAP, in);
}
const struct ks_ops ks_local = {.read_key = read_key, .write_key = write_key, .save_keys = save_keys,
                                .read_obj = read_obj, .write_obj = write_obj};

static int macro_unsaved(uint32_t slot, const char *name, size_t size, bool unsaved, void *user) {
    ARG_UNUSED(slot); ARG_UNUSED(name); ARG_UNUSED(size);
    if (unsaved) *(bool *)user = true;
    return 0;
}
/* Edits previewed in Studio but not saved yet must not spread. */
bool ks_unsaved(void) {
    static const char *const arrays[] = {ZMK_RUNTIME_COMBO_COMBOS_KEY, ZMK_RUNTIME_COMBO_NAMES_KEY,
                                         ZMK_RUNTIME_COMBO_BEHAVIORS_KEY};
    static const char *const globals[][2] = {
        {ZMK_RUNTIME_COMBO_SUBSYSTEM_ID, ZMK_RUNTIME_COMBO_TIMEOUT_MS_KEY},
        {ZMK_RUNTIME_COMBO_SUBSYSTEM_ID, ZMK_RUNTIME_COMBO_SLOW_RELEASE_KEY},
        {ZMK_RUNTIME_COMBO_SUBSYSTEM_ID, ZMK_RUNTIME_COMBO_REQUIRE_PRIOR_IDLE_MS_KEY},
        {ZMK_RUNTIME_MACRO_SUBSYSTEM_ID, ZMK_RUNTIME_MACRO_TAP_MS_KEY}};
    if (zmk_keymap_check_unsaved_changes() || zmk_runtime_tapdance_has_unsaved_changes()) return true;
    bool unsaved = false;
    (void)zmk_runtime_macro_for_each(macro_unsaved, &unsaved);
    for (unsigned a = 0; a < ARRAY_SIZE(arrays); a++)
        for (unsigned i = 0; i < KS_COMBOS; i++)
            unsaved |= zmk_custom_setting_has_unsaved_value(
                zmk_custom_setting_find_array_element(ZMK_RUNTIME_COMBO_SUBSYSTEM_ID, arrays[a], i));
    for (unsigned i = 0; i < ARRAY_SIZE(globals); i++)
        unsaved |= zmk_custom_setting_has_unsaved_value(zmk_custom_setting_find(globals[i][0], globals[i][1]));
    return unsaved;
}
void ks_discard(void) {
    uint32_t count;
    if (!ks_unsaved()) return;
    if (zmk_keymap_check_unsaved_changes()) (void)zmk_keymap_discard_changes();
    (void)zmk_custom_settings_discard_scope(ZMK_RUNTIME_MACRO_SUBSYSTEM_ID, NULL, NULL, &count);
    (void)zmk_custom_settings_discard_scope(ZMK_RUNTIME_COMBO_SUBSYSTEM_ID, NULL, NULL, &count);
    (void)zmk_runtime_tapdance_discard(&count);
    zmk_runtime_combo_invalidate_cache();
}
