"""Run the actual routing work item with no BLE worker progress and held keys."""
from pathlib import Path
import subprocess
import tempfile

dual = Path(__file__).resolve().parents[1]
source = (dual / "src/link.c").read_text()
start = source.index("static void select_host(struct k_work *work) {")
end = source.index("__attribute__", start)
worker = source[start:end]
scan = source[source.index("enum scan_mode {"):source.index("void velvet_left_progress")]
test = r"""
#include <assert.h>
#include <stdint.h>
#include "link.h"
#define ARG_UNUSED(x) (void)(x)
#define K_SEM_DEFINE(n,a,b) int n
#define k_sem_give(p) (*(p)=1)
#define K_MSEC(n) (n)
#define atomic_get(p) (*(p))
#define atomic_inc(p) ((*(p))++)
#define atomic_set(p,n) (*(p)=(n))
#define bt_le_scan_cb_register(p) ((void)(p))
#define k_work_reschedule(p,n) ((void)(p),(void)(n))
#define ZMK_ACTIVITY_SLEEP 2
typedef int atomic_t,atomic_val_t;
struct k_work { int dummy; };
static int callback_registered, select_work, scan_callbacks;
static int ack_generation=1,seen,radio_started=1,route_error,ready=1;
static int link_retries,route_changes,target,repairs,busy=1,pending;
static uint32_t now,last_seen,last_proof,radio_start,discovery_start;
static uint32_t k_uptime_get_32(void){return now;}
bool velvet_target_ready(void){return ready;}
static int linked_now;
static int velvet_esb_connected(void){return linked_now;}
static int velvet_esb_pending(void){return pending;}
static int velvet_keys_busy(void){return busy;}
static int typed;
static int velvet_recently_typed(void){return typed||busy;}
static int zmk_activity_get_state(void){return 0;}
static void velvet_esb_restart(int next){assert(next==!busy);pending=1;}
static void velvet_rebuild_session(void){repairs++;}
static void velvet_hop_reset(void){}
static void velvet_kick_grant(void){}
static int esb_link_set_enabled(bool on){assert(on);return 0;}
static int velvet_left_reboot_to(unsigned mode){(void)mode;return -1;}
"""
main = r"""
int main(void){
    select_host(NULL);
    assert(scan_goal==SCAN_NORMAL);
    scan_stage=3; /* stalled HCI stop. No consumer for the scan semaphore */
    now=11999;select_host(NULL);assert(!repairs);
    now=12000;select_host(NULL);
    assert(repairs==1 && pending && !target && scan_goal==SCAN_OFF);
    now=23999;select_host(NULL);assert(repairs==1);
    now=24000;select_host(NULL);assert(repairs==2);
    pending=0;ack_generation++;now++;select_host(NULL);
    seen=1;last_seen=++now;select_host(NULL);assert(!target);
    busy=0;now++;select_host(NULL);
    assert(target && route_changes==1 && repairs==2 && route_ticks==8);
    /* A linked Nano route scans only after typing has gone quiet. */
    pending=0;target=0;seen=0;linked_now=1;typed=1;ack_generation++;
    now=radio_start=100000;select_host(NULL);assert(scan_goal==SCAN_OFF);
    typed=0;ack_generation++;select_host(NULL);assert(scan_goal==SCAN_NORMAL);
    /* Losing the link while typing must not suppress discovery. */
    typed=1;linked_now=0;select_host(NULL);assert(scan_goal==SCAN_NORMAL);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "check"
    subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror","-I",str(dual),
                    "-x","c","-","-o",str(exe)],input=test+scan+worker+main,text=True,check=True)
    subprocess.run([exe],check=True)
print("Left route: stalled scan, held key, timed recovery and host handoff passed")
