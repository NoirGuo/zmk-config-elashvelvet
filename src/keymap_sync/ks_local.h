/* SPDX-License-Identifier: MIT */
#pragma once
#include "ks_core.h"
/* The live keymap, macros and combos of this image, in Nano terms. */
struct ks_ops {
    void (*read_key)(uint8_t layer, uint8_t pos, struct ks_key *out);
    int (*write_key)(uint8_t layer, uint8_t pos, const struct ks_key *key); /* memory only */
    int (*save_keys)(void);
    void (*read_obj)(unsigned obj, struct ks_obj *out);
    int (*write_obj)(unsigned obj, const struct ks_obj *in); /* saves */
};
extern const struct ks_ops ks_local;
bool ks_unsaved(void);
void ks_discard(void);
/* Counters for the read-only USB diagnostics. */
enum { KS_D_STATE, KS_D_RUNS, KS_D_WRITTEN, KS_D_REFUSED, KS_D_ERROR, KS_D_GEN, KS_D_LAST_MS, KS_D_COUNT };
extern uint32_t ks_diag[KS_D_COUNT];
