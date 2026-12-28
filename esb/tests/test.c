#include "esb_wire.h"
#include "esb_keepalive.h"
#include "hop_policy.h"

int main(void) {
    uint8_t mask[] = {0xff,3}, anchors[] = {0x11,2};
    int8_t energy[10] = {-10,-20,-30,-25,-50,-30,-22,-31,-32,-42};
    assert(hop_policy_survey_mask(energy,10,anchors,6,-65,mask)==4);
    assert((mask[0] & 0x11)==0x11 && (mask[1]&2));
    for (int i=0;i<256;i++)
        assert(hop_policy_mask_get(mask,hop_policy_channel_for_epoch_masked(i,mask,10)));
    uint8_t losses[3]={0,0,0}, weights[3]={1,1,1};
    assert(!hop_policy_hop_vote(losses,weights,3,24));
    losses[0]=losses[1]=losses[2]=8;
    assert(hop_policy_hop_vote(losses,weights,3,24));
    uint8_t a[10]={0}, b[10]={0};
    assert(ESB_KEEPALIVE_BITMAP_BYTES==10);
    for (int key=0;key<77;key++) {
        esb_keepalive_bitmap_set(a,key,true);
        assert(esb_keepalive_bitmap_diff_next(a,b,0)==key);
        assert(esb_keepalive_key_verdict(a,key,true)==ESB_KEEPALIVE_KEY_HEAL_LOST_RELEASE);
        esb_keepalive_bitmap_set(a,key,false);
        assert(esb_keepalive_key_verdict(a,key,false)==ESB_KEEPALIVE_KEY_DROP_ORPHAN_RELEASE);
    }
    uint8_t packet[48];
    struct zmk_split_transport_peripheral_event tx={
        .type=ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_RELAY_EVENT},rx;
    assert(sizeof(struct zmk_split_transport_central_command)<=48);
    strcpy(tx.data.relay_event.event_type,"vldack");
    tx.data.relay_event.header.event_data_size=12;
    size_t size=esb_wire_encode_event(packet,sizeof(packet),&tx);
    assert(size && esb_wire_decode_event(packet,size,&rx)==size);
    assert(!strcmp(rx.data.relay_event.event_type,"vldack"));
    assert(!esb_wire_decode_event(packet,size-1,&rx));
    tx.data.relay_event.header.event_data_size=25;
    size=esb_wire_encode_event(packet,sizeof(packet),&tx);
    assert(!esb_wire_decode_event(packet,size,&rx));
}
