#include <assert.h>
#include <stdio.h>
#include "../../velvet/dual/link.h"

#define HOP_COUNT 10
#define ESB_HOP_SWEEP_DWELL_WINDOWS 6
#define atomic_get(p) (*(p))
static bool link_acked, degrade_undo_armed;
static unsigned sweep_windows, tuned;
static uint8_t hop_index, advertised;
uint8_t velvet_host_channel(void) { return advertised; }
static uint8_t hop_channel_at(uint8_t i) { return 74 + i; }
static void apply_hop_channel(void) { tuned = hop_channel_at(hop_index); }
#include "../acquire.inc"

int main(void) {
    uint8_t ad[] = {VELVET_HINT_HEADER, 74};
    assert(!velvet_decode_channel(ad, 5));
    assert(velvet_decode_channel(ad, sizeof(ad)) == 74);
    ad[5] = 84;
    assert(!velvet_decode_channel(ad, sizeof(ad)));
    ad[5] = 83; ad[4]++;
    assert(!velvet_decode_channel(ad, sizeof(ad)));
    assert(!try_host_channel());
    advertised = 83;
    for (int i=0;i<16;i++) assert(try_host_channel() && tuned == 83);
    for (int i=0;i<60;i++) assert(!try_host_channel());
    assert(try_host_channel());
    advertised = 76;
    assert(try_host_channel() && tuned == 76);
    link_acked = true; advertised = 77;
    assert(!try_host_channel() && tuned == 76);
    link_acked = false;
    assert(try_host_channel() && tuned == 77);
    advertised = 0;
    assert(!try_host_channel());
    puts("Discovery hint, channel acquisition, fallback sweep and link lock passed");
}
