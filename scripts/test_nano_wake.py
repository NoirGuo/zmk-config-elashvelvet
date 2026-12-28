"""Host tests using patched upstream code, without a firmware build."""
from pathlib import Path
import subprocess
import sys
import tempfile
import patch_nano_wake

app, zephyr, watchdog = map(Path, sys.argv[1:])
files = [app/'src/studio'/f for f in ('rpc.c','uart_rpc_transport.c','gatt_rpc_transport.c')]
files += [app/'src/usb.c', zephyr/'kernel/work.c', watchdog/'src/watchdog_freeze.c']
before = [p.read_text() for p in files]
patch_nano_wake.patch(app, zephyr, watchdog)
assert before == [p.read_text() for p in files]
rpc, uart, ble, usb, kernel, freeze = before
assert 'k_mutex_lock(&rpc_transport_mutex, K_FOREVER)' not in rpc
assert 'if (nano_tx_stalled(progress)) return false;' in rpc
assert rpc.count('nano_tx_stalled(nano_tx_started)') == 2
assert 'ring_buf_space_get(rpc_buf) < len' in ble
assert 'if (ret < 0) {\n            bt_conn_unref(conn);' in ble
assert 'if (queue == &k_sys_work_q) velvet_running_handler = (uintptr_t)handler;' in kernel
assert 'nano_last_freeze[3] __noinit' in freeze
assert 'status == USB_DC_RESUME || status == USB_DC_CONFIGURED' in usb

def block(s, start, end):
    a=s.index(start)
    return s[a:s.index(end,a)]

code = r"""
#include <stdbool.h>
#include <stdint.h>
#include <assert.h>
#include <string.h>
#define ARG_UNUSED(x) (void)(x)
#define MAX(x,y) ((x)>(y)?(x):(y))
#define ZMK_TRANSPORT_USB 1
#define USB_DC_SUSPEND 5
#define __noinit
typedef int atomic_t;
typedef int atomic_val_t;
#define atomic_get(v) (*(v))
#define atomic_cas(v,x,y) ((*(v)==(x)) ? (*(v)=(y),1) : 0)
#define K_WORK_DELAYABLE_DEFINE(n,f) int n
static int retries,failed;
#define k_work_reschedule(w,t) ((void)*(w),retries++)
struct k_work {int unused;};
static int ready,status,keyboard,consumer,held,usb_active;
struct endpoint {int transport;};
static struct endpoint zmk_endpoint_get_selected(void){return (struct endpoint){usb_active};}
static int zmk_usb_get_status(void){return status;}
static bool zmk_usb_is_hid_ready(void){return ready;}
static int zmk_usb_hid_send_keyboard_report(void){keyboard=held;return failed;}
static int zmk_usb_hid_send_consumer_report(void){consumer++;return 0;}
static uint32_t fake_now;
static int sysq;
#define k_current_get() sysq
#define k_work_queue_thread_get(x) 1
#define k_uptime_get_32() fake_now
struct ring_buf {uint32_t pending,size;};
static struct ring_buf tx;
#define zmk_rpc_get_tx_buf() (&tx)
#define ring_buf_size_get(b) ((b)->pending)
#define uart_irq_tx_ready(d) 1
typedef struct { void *state; } pb_ostream_t;
#define FRAMING_SOF 171
#define FRAMING_ESC 172
#define FRAMING_EOF 173
#define LOG_WRN(...) ((void)0)
#define K_MSEC(ms) (ms)
#define k_sleep(ms) (fake_now+=(ms))
static uint8_t wire[16];
static uint32_t writable_at,used;
static struct ring_buf rpc_tx_buf;
static uint32_t ring_buf_put_claim(struct ring_buf *b,uint8_t **ptr,size_t n) {
    *ptr=wire+used;
    return fake_now>=writable_at && n>0 ? 1 : 0;
}
static void ring_buf_put_finish(struct ring_buf *b,unsigned n){used+=n;}
static void kick(struct ring_buf *b,unsigned n,bool done,void *state){}
static struct transport {void (*tx_notify)(struct ring_buf*,unsigned,bool,void*);} link_mock={kick};
static struct transport *selected_transport=&link_mock;
static int room,calls;
static int fill(uint32_t len){ assert(++calls < 10); return room<(int)len?room:(int)len; }
#define uart_fifo_fill(d,p,n) fill(n)
static unsigned ring_buf_get_claim(struct ring_buf *b,uint8_t **p,unsigned n){
    *p=0; return b->pending < n ? b->pending : n;
}
static void ring_buf_get_finish(struct ring_buf *b,int n){b->pending-=n;}
""" + block(rpc,'static bool nano_on_sysq','static pb_ostream_t pb_ostream_for_tx_buf') + \
block(usb,'static atomic_t nano_resync','static void raise_usb_status_changed_event') + \
block(freeze,'static volatile uint32_t nano_last_freeze','static void watchdog_freeze_channel_fired') + \
'\nstatic void tx_cb(void){\n' + block(uart,'    if (uart_irq_tx_ready(uart_dev))','\n}\n') + r"""
}
int main(void){
    tx.size=256;tx.pending=64;
    room=0;tx_cb();assert(tx.pending==64 && calls==1);
    room=-1;tx_cb();assert(tx.pending==64 && calls==2);
    room=12;tx_cb();assert(tx.pending==52 && calls==3);
    room=100;tx_cb();assert(tx.pending==0 && calls==4);
    sysq=1;nano_tx_started=UINT32_MAX-10;
    fake_now=3;assert(!nano_tx_stalled(0));fake_now=4;assert(nano_tx_stalled(0));
    sysq=0;fake_now=2000;assert(!nano_tx_stalled(1001));assert(nano_tx_stalled(1000));
    pb_ostream_t stream={0};
    uint8_t data[]={FRAMING_SOF,42};
    sysq=1;fake_now=nano_tx_started=0;writable_at=5000;
    assert(!rpc_tx_buffer_write(&stream,data,sizeof(data)) && fake_now==15);
    sysq=0;assert(!rpc_tx_buffer_write(&stream,data,sizeof(data)) && fake_now==1015);
    writable_at=1018;
    assert(rpc_tx_buffer_write(&stream,data,sizeof(data)));
    assert(used==3 && wire[0]==FRAMING_ESC && wire[1]==FRAMING_SOF && wire[2]==42);
    ready=1;usb_active=1;status=USB_DC_SUSPEND;
    keyboard=7;held=0;nano_resync=1;nano_restore_hid(0);assert(keyboard==7 && consumer==0);
    status=0;nano_resync=1;nano_restore_hid(0);assert(keyboard==0 && consumer==1);
    held=5;nano_restore_hid(0);assert(keyboard==0);
    nano_resync=1;nano_restore_hid(0);assert(keyboard==5 && consumer==2);
    held=0;usb_active=0;nano_resync=1;nano_restore_hid(0);assert(keyboard==5 && consumer==2);
    usb_active=1;failed=1;nano_resync=3;
    for(int i=0;i<10;i++) nano_restore_hid(0);
    assert(retries==2 && !nano_resync && consumer==5);
    uint32_t handler,sec;
    velvet_freeze_snapshot(&handler,&sec);assert(!handler && !sec);
    nano_last_freeze[0]=123; nano_last_freeze[1]=25;
    nano_last_freeze[2]=0x564c5431U^123^25;
    velvet_freeze_snapshot(&handler,&sec);assert(handler==123 && sec==25);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/'test'
    subprocess.run(['cc','-std=c11','-Wall','-Werror','-x','c','-','-o',exe],input=code,text=True,check=True)
    subprocess.run([exe],timeout=3,check=True)
print('Nano CDC backpressure, timeout wrap, USB resume, BLE isolation and freeze snapshot passed')
