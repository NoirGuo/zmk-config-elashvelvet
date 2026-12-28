/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static inline bool velvet_legacy_host_name(const char *name) {
    return name && strcmp(name, "Velvet46 Right") == 0;
}
/* Discovery only. Key traffic uses ESB. */
#define VELVET_HOST_BEACON_UUID \
    0x8a,0x61,0x47,0xb0,0x24,0x99,0x4f,0x82,0x9a,0xe1,0x5b,0xc7,0x11,0x6e,0x40,0xe1
/* Optional private discovery hint. Never substitute a channel outside the
 * shared pool or lock out the upstream sweep on a stale broadcast. */
#define VELVET_HINT_HEADER 0xff,0xff,'V','E',1
static inline uint8_t velvet_decode_channel(const uint8_t *p, unsigned n) {
    const uint8_t header[] = {VELVET_HINT_HEADER};
    if (n != sizeof(header)+1 || memcmp(p, header, sizeof(header))) return 0;
    return p[5] >= 74 && p[5] <= 83 ? p[5] : 0;
}
uint8_t velvet_host_channel(void);
#define VELVET_DISCOVERY_MS 1200u
#define VELVET_HOST_LEASE_MS 6000u
/* Keepalive is at most 128 ms apart. Require actual acknowledgements
 * for channel lock, even when no TX failure interrupt arrives. */
static inline bool velvet_ack_fresh(uint32_t now, uint32_t last) {
    return (uint32_t)(now - last) < 1000u;
}
static inline bool velvet_recover_lost_peer(bool proven, uint32_t lost_ms) {
    /* Only restart a previously confirmed link. Retry at most once per 12 s. */
    return proven && lost_ms >= 12000u;
}
static inline bool velvet_host_live(bool seen, uint32_t last, uint32_t now) {
    return seen && (uint32_t)(now - last) < VELVET_HOST_LEASE_MS;
}
/* Do not abandon a working right-host connection on a missed beacon. */
static inline unsigned velvet_choose_host(unsigned current, bool live, bool connected) {
    if (live) return 1;
    return current == 1 && connected ? 1 : 0;
}
void velvet_link_start(void);
uint8_t velvet_left_identity(void);
bool velvet_target_ready(void);
uint32_t velvet_route_diag(void);
static inline uint32_t velvet_pack_route(unsigned reports, unsigned matches,
                                         unsigned flags, int error) {
    return 0xe1000000u | ((flags & 15u) << 20) |
           ((matches > 15 ? 15 : matches) << 16) |
           ((reports > 255 ? 255 : reports) << 8) | (uint8_t)error;
}

/* Give a new right-host route time for a complete ten-channel sweep
 * before passive scanning competes for RADIO again. */
static inline bool velvet_need_scan(bool ready, bool target, bool connected, uint32_t elapsed) {
    if (!ready) return true;
    if (target) return !connected && elapsed >= 2500u &&
                       (elapsed - 2500u) % 3000u < 500u;
    /* Nano: let a full 10 x 6 x 32ms ESB sweep complete without passive
     * scanning. Still listen for the host for 500ms in every cycle. */
    return elapsed % (connected ? 2000u : 3000u) < 500u;
}

/* Apply address changes at the next ESB grant, never in a BLE callback. */
enum velvet_route_step { ROUTE_WAIT, ROUTE_START, ROUTE_START_HOST, ROUTE_RETARGET };
static inline enum velvet_route_step velvet_route_step(bool ready, bool target,
        bool live, bool connected, uint32_t boot_ms, uint32_t lost_ms) {
    if (!ready) {
        if (live) return ROUTE_START_HOST;
        return boot_ms < VELVET_DISCOVERY_MS ? ROUTE_WAIT : ROUTE_START;
    }
    if (target && lost_ms < VELVET_HOST_LEASE_MS) return ROUTE_WAIT;
    return velvet_choose_host(target, live, connected) != target ? ROUTE_RETARGET : ROUTE_WAIT;
}
