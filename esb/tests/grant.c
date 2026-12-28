// SPDX-License-Identifier: MIT
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#define IS_ENABLED(x) (x)
#define CONFIG_VELVET_DUAL_LEFT (!HOST)
#define CONFIG_VELVET_DUAL_RIGHT HOST
#define CONFIG_ZMK_SPLIT_ROLE_CENTRAL HOST
#define NVIC_GetEnableIRQ(x) 1
#define NVIC_EnableIRQ(x) ((void)0)
#define NVIC_ClearPendingIRQ(x) ((void)0)
typedef int atomic_t,atomic_val_t,zmk_split_esb_timeslot_callback_type_t;
#define atomic_inc(p) ((*(p))++)
#define atomic_get(p) (*(p))
static int atomic_set(int*p,int v){int old=*p;*p=v;return old;}
struct esb_config {int x;};
struct esb_payload {int v;uint8_t noack,length,data[48];};
#define CONFIG_ESB_TX_FIFO_SIZE 8
static uint32_t cycles __attribute__((unused));
#define k_cycle_get_32() cycles
#define k_ms_to_cyc_ceil32(ms) ((ms)*32768u/1000u+1u)
struct {int EVENTS_READY,EVENTS_END;} radio;
#define NRF_RADIO (&radio)
#define APP_TS_STOPPED 0
static int tx,disabled,grant,full;
static uint32_t channel,goal=74;
static uint32_t hop_current_channel(void){return goal;}
static int esb_get_rf_channel(uint32_t*p){*p=channel;return 0;}
#if !HOST
static struct esb_payload fifo[8];
static unsigned front,count;
static bool idle=true;
static bool esb_is_idle(void){return idle;}
unsigned velvet_tx_unacked(void){return count;}
const struct esb_payload *velvet_tx_peek(unsigned i){return &fifo[(front+i)%8];}
#endif
static int esb_write_payload(const struct esb_payload*p){
    assert(grant && goal==channel);
    if(full)return -ENOMEM;
#if !HOST
    if(count==8)return -ENOMEM;
    fifo[(front+count++)%8]=*p;
#endif
    tx+=p->v;return 0;
}
static void esb_disable(void){
    assert(grant);disabled++;
#if !HOST
    front=count=0;
#endif
}
static int esb_init(struct esb_config*c){(void)c;return 0;}
static int esb_link_radio_setup(void){channel=goal;return 0;}
#if HOST
static int velvet_rx_count;
static void esb_stop_rx(void){assert(grant);}
#else
static int restart_address,left_ok,left_fail;
static void esb_link_apply_pending(void){assert(grant);}
static void esb_flush_tx(void){assert(grant && idle);front=count=0;}
static void esb_start_tx(void){assert(grant);}
#endif
#include "../slot.inc"
#if !HOST
static struct esb_payload packet(int id,bool key){
    struct esb_payload p={.v=id,.length=19};
    p.data[0]=key?0:0xff;p.data[3]=0xfa;
    return p;
}
static void expect(const int *ids,unsigned n){
    assert(count==n);
    for(unsigned i=0;i<n;i++)assert(velvet_tx_peek(i)->v==ids[i]);
}
#define EXPECT(...) do{const int e[]={__VA_ARGS__};expect(e,sizeof(e)/sizeof(*e));}while(0)
static void put(int id,bool key){struct esb_payload p=packet(id,key);assert(!velvet_slot_send(&p));}
static void ack(void){assert(count);front=(front+1)%8;count--;}
static void unacked_keys(void){
    grant=1;ownership(1);
    /* Acked keys and keepalives are not repeated after a grant ends. */
    put(1,true);put(2,false);put(3,true);put(4,true);
    velvet_grant_service();EXPECT(1,2,3,4);
    ack();ownership(0);
    put(5,true);
    ownership(1);EXPECT(3,4,5);
    /* A flush keeps keys in order and restarts them on the same tick. */
    put(6,true);velvet_drop_tx();velvet_grant_service();EXPECT(3,4,5,6);
    /* Never flush below a transaction started after the failure. */
    idle=false;velvet_drop_tx();velvet_grant_service();EXPECT(3,4,5,6);idle=true;
    /* Repeated grant loss does not renew the age limit. */
    cycles+=k_ms_to_cyc_ceil32(RESEND_MS)-1;ownership(0);ownership(1);EXPECT(3,4,5,6);
    cycles+=2;put(7,true);ownership(0);ownership(1);EXPECT(7);
    /* A full FIFO keeps older unacked keys ahead of new ones. */
    ownership(0);full=1;ownership(1);assert(!count);put(8,true);
    full=0;velvet_grant_service();EXPECT(7,8);
    ownership(0);ownership(1);EXPECT(7,8);
    /* Changing receiver discards everything typed for the old one. */
    velvet_esb_restart(1);ownership(0);ownership(1);assert(!count && !resend_count);
    /* Wrapped cycle counter and FIFO indices. */
    cycles=UINT32_MAX-10;
    for(int i=0;i<1000;i++){
        put(100+i,true);velvet_grant_service();EXPECT(100+i);
        cycles+=7;ownership(0);ownership(1);EXPECT(100+i);
        ack();
    }
    ownership(0);grant=0;
}
#endif
int main(void){
    struct esb_payload p={1};
    for(int i=0;i<1000;i++){
        grant=1;ownership(1);grant=0;
        assert(velvet_slot_send(&p)==0 && tx==i);
        goal=goal==74?75:74;
        grant=1;assert(velvet_grant_retune());ownership(0);ownership(0);grant=0;
        velvet_grant_service();assert(tx==i);
        grant=1;full=1;ownership(1);assert(tx==i);
        full=0;velvet_grant_service();assert(tx==i+1);
        ownership(0);grant=0;
    }
    assert(disabled==2000);
#if !HOST
    unacked_keys();
#endif
    puts(HOST?"host grant tests passed":"left grant tests passed");
}
