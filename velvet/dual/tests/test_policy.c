#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../policy.h"
#include "../link.h"
#include "../auto.h"
int main(void) {
    assert(!velvet_stalled(8999, 1000) && velvet_stalled(9000, 1000));
    assert(!velvet_stalled(1000, UINT32_MAX - 1000) && velvet_stalled(8000, UINT32_MAX - 1000));
    assert(velvet_handoff_policy(0,0,0,0)==VELVET_DIRECT);
    assert(velvet_handoff_policy(0,0x80,0,0)==VELVET_DIRECT);
    assert(velvet_handoff_policy(0x40,0,0,0)==VELVET_RESET_ONCE);
    assert(velvet_handoff_policy(0,0x380,0,0)==VELVET_RESET_ONCE);
    assert(velvet_handoff_policy(0x40,0x380,0,0)==VELVET_RESET_ONCE);
    assert(velvet_handoff_policy(0x40,0x380,0x57,0)==VELVET_DIRECT);
    assert(velvet_handoff_policy(0x40,0x380,0,0x21)==VELVET_DIRECT);
    assert(velvet_handoff_policy(0x40,0x380,0,VELVET_HANDOFF_COOKIE)==VELVET_AFTER_RESET);
    assert(velvet_handoff_policy(0,0,VELVET_DFU_SKIP,VELVET_HANDOFF_COOKIE)==VELVET_AFTER_RESET);
    assert(velvet_handoff_policy(0,0,0,VELVET_HANDOFF_COOKIE)==VELVET_AFTER_RESET);
    assert(velvet_legacy_host_name("Velvet46 Right"));
    assert(!velvet_legacy_host_name("Velvet46 Right 2"));
    assert(!velvet_legacy_host_name("Velvet Pro"));
    assert(!velvet_legacy_host_name("Velvet46"));
    assert(!velvet_legacy_host_name(NULL));
    assert(velvet_crc32((const uint8_t *)"123456789", 9) == 0xcbf43926u);
    uint32_t words[8]; memset(words, 255, sizeof(words));
    assert(velvet_read_mode(words, 8) == 0);
    words[0] = VELVET_MODE_MAGIC | 1; /* Torn record must not select B. */
    assert(velvet_read_mode(words, 8) == 0);
    words[1] = ~words[0]; assert(velvet_read_mode(words, 8) == 1);
    words[2] = VELVET_MODE_MAGIC; words[3] = ~words[2]; assert(velvet_read_mode(words, 8) == 0);
    words[4] = 0x12345678; words[5] = ~words[4]; assert(velvet_read_mode(words, 8) == 0);
    /* A manual choice reads as standalone, and a release keeps the mode. */
    words[4] = VELVET_MODE_MAGIC | 1 | VELVET_MODE_HOLD; words[5] = ~words[4];
    assert(velvet_read_mode(words, 8) == 1 && velvet_read_record(words, 8) == 3);
    words[6] = VELVET_MODE_MAGIC | 1; words[7] = ~words[6];
    assert(velvet_read_mode(words, 8) == 1 && velvet_read_record(words, 8) == 1);
    words[6] = VELVET_MODE_MAGIC | VELVET_MODE_HOLD; words[7] = ~words[6];
    assert(velvet_read_record(words, 8) == 3); /* Hold without standalone is not valid. */
    /* Leaving Dongle mode. */
    assert(!velvet_dongle_lost(true, 2999, 0) && velvet_dongle_lost(true, 3000, 0));
    assert(!velvet_dongle_lost(false, 4999, 0) && velvet_dongle_lost(false, 5000, 0));
    assert(!velvet_dongle_lost(true, 5, UINT32_MAX - 10));
    /* Only the Nano's own frame counts, not other scanner broadcasts. */
    uint8_t frame[17] = {0xff, 0xff, 0xab, 0xce, 1};
    assert(velvet_is_nano_frame(frame, 17) && !velvet_is_nano_frame(frame, 16));
    frame[3] = 0xcd; assert(!velvet_is_nano_frame(frame, 17));
    /* Prefer Dongle when not held; chosen by hand never auto-switches back. */
    assert(velvet_presence(false, true) == VELVET_GO_DONGLE);
    assert(velvet_presence(false, false) == VELVET_STAY);
    assert(velvet_presence(true, true) == VELVET_STAY);
    assert(velvet_presence(true, false) == VELVET_STAY);
    assert(velvet_vector_valid(0x20040000, 0x27009, 0x27000, 0x28000));
    assert(!velvet_vector_valid(0x20040004, 0x27009, 0x27000, 0x28000));
    assert(!velvet_vector_valid(0x20040000, 0x26009, 0x27000, 0x28000));
    assert(!velvet_vector_valid(0x20040000, 0x27008, 0x27000, 0x28000));
    assert(VELVET_SLOT_A_LIMIT == VELVET_SLOT_B_START && VELVET_SLOT_B_LIMIT == VELVET_SYNC_START && VELVET_SYNC_START + 0x5000 == VELVET_SLOT_B_NVS);
    assert(VELVET_SLOT_B_NVS + 0x4000 == VELVET_MODE_JOURNAL);
    assert(VELVET_MODE_JOURNAL + VELVET_PAGE_SIZE == VELVET_SLOT_A_NVS);
    struct velvet_chord_state chord = {0}; bool switched;
    assert(!velvet_chord_event(&chord, 0, true, 0, &switched));
    assert(velvet_chord_event(&chord, 5, true, 100, &switched));
    assert(!velvet_chord_event(&chord, 0, false, 2200, &switched) && !switched);
    assert(velvet_chord_event(&chord, 5, false, 2300, &switched) && switched);
    memset(&chord, 0, sizeof(chord));
    velvet_chord_event(&chord, 0, true, 0, &switched);
    velvet_chord_event(&chord, 5, true, 100, &switched);
    velvet_chord_event(&chord, 5, false, 500, &switched);
    velvet_chord_event(&chord, 0, false, 600, &switched); assert(!switched);
    memset(&chord, 0, sizeof(chord));
    velvet_chord_event(&chord, 0, true, 0, &switched);
    velvet_chord_event(&chord, 5, true, 100, &switched);
    velvet_chord_event(&chord, 1, true, 2200, &switched);
    velvet_chord_event(&chord, 1, false, 2300, &switched);
    velvet_chord_event(&chord, 5, false, 2400, &switched);
    velvet_chord_event(&chord, 0, false, 2500, &switched); assert(!switched);
    assert(velvet_need_scan(false,1,false,0));
    assert(velvet_need_scan(true,0,true,10000));
    assert(!velvet_need_scan(true,0,true,10500));
    assert(velvet_need_scan(true,0,false,3000));
    for (unsigned t=3500;t<6000;t++) assert(!velvet_need_scan(true,0,false,t));
    assert(velvet_need_scan(true,0,false,6000));
    assert(!velvet_need_scan(true,1,false,2499));
    assert(velvet_need_scan(true,1,false,2500));
    assert(!velvet_need_scan(true,1,true,5000));
    for (unsigned t=3000;t<5500;t++) assert(!velvet_need_scan(true,1,false,t));
    assert(velvet_need_scan(true,1,false,5500));
    assert(velvet_ack_fresh(999,0) && !velvet_ack_fresh(1000,0));
    assert(velvet_ack_fresh(5,UINT32_MAX-10));
    assert(!velvet_recover_lost_peer(false,UINT32_MAX));
    assert(!velvet_recover_lost_peer(true,11999));
    assert(velvet_recover_lost_peer(true,12000));
    assert(velvet_choose_host(0, false, true) == 0);
    assert(velvet_choose_host(0, true, true) == 1); /* leave Nano for right */
    assert(velvet_choose_host(1, false, true) == 1); /* packet loss is not a mode switch */
    assert(velvet_choose_host(1, false, false) == 0); /* disconnected + expired -> Nano */
    assert(velvet_host_live(true, UINT32_MAX - 5, 10));
    assert(!velvet_host_live(true, 100, 6100));
    assert(!velvet_host_live(false, 100, 101));
    assert(velvet_route_step(false,0,false,false,1199,0)==ROUTE_WAIT);
    assert(velvet_route_step(false,0,false,false,1200,0)==ROUTE_START);
    assert(velvet_route_step(false,1,false,false,1200,0)==ROUTE_START);
    assert(velvet_route_step(false,0,true,false,100,100)==ROUTE_START_HOST);
    assert(velvet_route_step(true,0,true,true,3000,3000)==ROUTE_RETARGET);
    assert(velvet_route_step(true,1,false,false,6000,5999)==ROUTE_WAIT);
    assert(velvet_route_step(true,1,false,false,6000,6000)==ROUTE_RETARGET);
    assert(velvet_route_step(true,1,false,true,9000,100)==ROUTE_WAIT);
    assert(velvet_route_step(true,1,true,false,9000,0)==ROUTE_WAIT);
    assert(velvet_pack_route(432,20,5,-5)==0xe15ffffbu);
    puts("Velvet dual policy: CRC, torn records, mode replay, vector validation and partitions passed");
}
