"""Compile the actual Pad history handlers with RAM-backed host settings."""
from pathlib import Path
import subprocess, tempfile

src=Path(__file__).resolve().parents[1]/'src'
logic='\n'.join(line for line in (src/'pad_history.c').read_text().splitlines()
                if not line.startswith(('#include <zephyr/', '#include <zmk/')))
mocks=r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <sys/types.h>
#include <string.h>
#define BUILD_ASSERT(x) _Static_assert(x,#x)
#define SETTINGS_STATIC_HANDLER_DEFINE(...)
#define ZMK_LISTENER(...)
#define ZMK_SUBSCRIPTION(...)
#define ZMK_USB_CONN_HID 2
#define zmk_usb_is_hid_ready() true
#define ZMK_EV_EVENT_BUBBLE 0
#define K_MSEC(x) (x)
#define K_SECONDS(x) ((x)*1000)
struct k_work {int value;};
struct k_spinlock {int held;};
typedef int k_spinlock_key_t;
static int k_spin_lock(struct k_spinlock *l){assert(!l->held);return l->held=1;}
static void k_spin_unlock(struct k_spinlock *l,int k){assert(l->held==k);l->held=0;}
#define K_WORK_DELAYABLE_DEFINE(name,cb) struct k_work name
static int64_t clock_ms;
static int64_t k_uptime_get(void){return clock_ms;}
static uint32_t k_uptime_get_32(void){return (uint32_t)clock_ms;}
static int64_t delay;
#define k_work_schedule(w,d) (delay=(d))
#define k_work_reschedule(w,d) (delay=(d))
static int hwinfo_get_reset_cause(uint32_t *v){*v=0x10;return 0;}
typedef ssize_t (*settings_read_cb)(void*,void*,size_t);
static unsigned char flash[192];
static int writes,fail;
static int settings_save_one(const char *key,const void *data,size_t n){
    assert(!strcmp(key,"pad_diag/history")&&n==sizeof(flash));
    if(fail)return -5;
    memcpy(flash,data,n);writes++;return 0;
}
static ssize_t read_flash(void *arg,void *dst,size_t n){
    (void)arg;memcpy(dst,flash,n);return n;
}
typedef struct zmk_usb_conn_state_changed {int conn_state;} zmk_event_t;
#define as_zmk_usb_conn_state_changed(e) (e)
'''
test=r'''
static void boot(void){
    memset(&history,0,sizeof(history));memset(&current,0,sizeof(current));
    loaded=false;next_save=clock_ms=0;
    pad_record_usb_init(-19);
    assert(!restore("history",sizeof(flash),read_flash,NULL));
    assert(!start_history());assert(!start_history());
    assert(current.reset==16 && current.usb_error==-19);
}
int main(void){
    boot();assert(current.boot==1);
    pad_record_adv(-12);pad_record_adv(0);
    pad_record_link(1,0);usb_event(&(zmk_event_t){2});
    clock_ms=500;save_work(&flush);
    assert(writes==1 && current.adv_attempts==2 && current.adv_error==-12);
    pad_record_link(0,8);clock_ms=600;save_work(&flush);
    assert(writes==1 && delay==59900);
    clock_ms=1900000;pad_record_power(0);assert(writes==2);
    pad_record_power(1);assert(writes==3);
    boot();assert(current.boot==2);
    struct pad_boot last;
    pad_read_history(1,(uint8_t*)&last);
    assert(last.boot==1 && last.reason==8 && last.sleep_ms==1900000);
    assert((last.flags&SUSPEND_FAILED) && (last.flags&USB_READY_SEEN) && !(last.flags&LINK_UP));
    fail=1;save_work(&flush);assert(current.store_error==-5 && writes==3);
    fail=0;clock_ms=62000;save_work(&flush);assert(writes==4);
    for(int n=3;n<=7;n++){boot();assert(current.boot==(unsigned)n);save_work(&flush);}
    for(int i=0;i<4;i++){pad_read_history(i,(uint8_t*)&last);assert(last.boot==7u-i);}
    pad_read_history(4,(uint8_t*)&last);assert(last.version==0);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/'history'
    subprocess.run(['cc','-Wall','-Werror','-std=c11','-I',str(src),'-x','c','-','-o',exe],
                   input=mocks+logic+test,text=True,check=True)
    subprocess.run([exe],check=True)
print('Pad: restore, rotation, early USB, link, sleep failure, rate limit, storage retry passed')
