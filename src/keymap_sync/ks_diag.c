/* SPDX-License-Identifier: MIT
 * Read-only counters over Studio RPC. No keys, names or macro contents. */
#include <zephyr/kernel.h>
#include <zmk/studio/custom.h>
#include <pb_encode.h>
#include "ks_local.h"

static uint8_t response[sizeof(ks_diag)];
static bool encode(pb_ostream_t *s, const pb_field_t *f, void *const *arg) {
    ARG_UNUSED(arg);
    return pb_encode_tag_for_field(s, f) && pb_encode_varint(s, sizeof(response) + 2) &&
           pb_encode_tag(s, PB_WT_STRING, 1) && pb_encode_string(s, response, sizeof(response));
}
static bool read_status(const zmk_custom_CallRequest *req, pb_callback_t *res) {
    if (req->payload.size != 2 || req->payload.bytes[0] != 8 || req->payload.bytes[1] != 1) return false;
    memcpy(response, ks_diag, sizeof(response));
    res->funcs.encode = encode;
    res->arg = NULL;
    return true;
}
static struct zmk_rpc_custom_subsystem_meta meta = {
    ZMK_RPC_CUSTOM_SUBSYSTEM_UI_URLS(), .security = ZMK_STUDIO_RPC_HANDLER_UNSECURED,
};
ZMK_RPC_CUSTOM_SUBSYSTEM(velvet_keymap_sync, &meta, read_status);
