// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

/* One 16-byte suffix. The size is a multiple of damex's sensor stride.
 * The receiver removes it before parsing sensor totals. */
#define EDGE_BYTES 16
#define EDGE_MAX 10
#define EDGE_MS 300
#define EDGE_TAG 0xfa
struct edge_history {
    uint32_t tick[EDGE_MAX];
    uint16_t stream, seq;
    uint8_t route, count, value[EDGE_MAX];
};
struct edge_cursor { uint16_t stream, seq; };

static inline void edge_pack(struct edge_history *h, uint8_t *p, uint32_t now,
                             uint16_t seed, uint8_t route, int edge) {
    if (!h->stream || route != h->route) {
        h->stream = h->stream ? (uint16_t)(h->stream + 1u) : seed;
        if (!h->stream) h->stream = 1;
        h->seq = h->count = 0;
        h->route = route;
    }
    while (h->count && now - h->tick[h->count-1] > EDGE_MS) h->count--;
    if (edge >= 0) {
        if (h->count < EDGE_MAX) h->count++;
        memmove(h->tick+1,h->tick,(h->count-1)*sizeof(h->tick[0]));
        memmove(h->value+1,h->value,h->count-1);
        h->tick[0]=now;
        h->value[0]=(uint8_t)edge;
        h->seq++;
    }
    p[0]=EDGE_TAG; p[1]=h->stream; p[2]=h->stream>>8;
    p[3]=h->seq; p[4]=h->seq>>8; p[5]=h->count;
    memcpy(p+6,h->value,h->count);
    memset(p+6+h->count,0,EDGE_MAX-h->count);
}

/* New sessions start from the current event or bitmap. Do not replay
 * typing that happened before a receiver booted or the route changed. */
static inline int edge_take(struct edge_cursor *c, const uint8_t *p, bool key) {
    uint16_t stream=p[1] | p[2]<<8, seq=p[3] | p[4]<<8;
    if (p[0]!=EDGE_TAG || !stream || p[5]>EDGE_MAX || (key && !p[5])) return -1;
    for (unsigned i=0;i<p[5];i++) if ((p[6+i]&127u)>=61) return -1;
    uint16_t gap=stream==c->stream ? (uint16_t)(seq-c->seq) : (uint16_t)key;
    if (gap>=0x8000u) return -1;
    c->stream=stream; c->seq=seq;
    return gap<=p[5] ? gap : (int)key;
}
