"""Exercise the generated PRX transitions with a host-only SDK stub."""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from shared_radio import preserve_host_reply

with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / 'ack.c'
    path.write_text('''#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
struct esb_payload { int value; };
struct payload_wrap { struct esb_payload *p_payload; struct payload_wrap *p_next; };
static struct payload_wrap *ack_pl_wrap_pipe[1];
static struct { bool ack_payload; } rx_pipe_info[1];
enum { ESB_MODE_PRX };
static struct { int mode; } esb_cfg;
static bool esb_initialized;
static int sent;
static int esb_write_payload(struct esb_payload *p) { sent=p->value; return 0; }
static void initialize_fifos(void) { ack_pl_wrap_pipe[0]=NULL; }
void esb_disable(void)
{
    initialize_fifos();
    esb_initialized=false;
}
void start(void) {
\tesb_initialized = true;
}
int main(void) {
    struct esb_payload a={1}, b={2};
    struct payload_wrap second={&b,NULL}, first={&a,NULL};
    start(); ack_pl_wrap_pipe[0]=&first; esb_disable();
    a.value=9; start(); assert(sent==1);
    sent=0; rx_pipe_info[0].ack_payload=true;
    ack_pl_wrap_pipe[0]=&first; esb_disable(); start(); assert(sent==0);
    first.p_next=&second; ack_pl_wrap_pipe[0]=&first; esb_disable(); start();
    assert(sent==2);
}
''')
    preserve_host_reply(path)
    subprocess.run(['cc','-std=c11','-Wall','-Werror',path,'-o',path.with_suffix('')],check=True)
    subprocess.run([path.with_suffix('')],check=True)
print('PRX pending, consumed and successor ACK tests passed')

# On Nano the halves can have different pending heads. Never replay Pad.
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / 'nano.c'
    path.write_text('''#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
struct esb_payload { int value, pipe; };
struct payload_wrap { struct esb_payload *p_payload; struct payload_wrap *p_next; };
static struct payload_wrap *ack_pl_wrap_pipe[3];
static struct { bool ack_payload; } rx_pipe_info[3];
enum { ESB_MODE_PRX };
static struct { int mode; } esb_cfg;
static bool esb_initialized;
static int sent[3];
static int esb_write_payload(struct esb_payload *p) { sent[p->pipe]=p->value; return 0; }
static void initialize_fifos(void) {
    for (int i=0;i<3;i++) { ack_pl_wrap_pipe[i]=NULL; rx_pipe_info[i].ack_payload=false; }
}
void esb_disable(void)
{
    initialize_fifos();
    esb_initialized=false;
}
void start(void) {
\tesb_initialized = true;
}
int main(void) {
    struct esb_payload a={1,0}, b={2,1}, c={3,1}, d={4,2};
    struct payload_wrap left={&a,NULL}, next={&c,NULL}, right={&b,&next}, pad={&d,NULL};
    start(); ack_pl_wrap_pipe[0]=&left; ack_pl_wrap_pipe[1]=&right; ack_pl_wrap_pipe[2]=&pad;
    rx_pipe_info[1].ack_payload=true;
    esb_disable(); a.value=9; c.value=9; start();
    assert(sent[0]==1 && sent[1]==3 && sent[2]==0);
    sent[0]=sent[1]=0; esb_disable(); start();
    assert(!sent[0] && !sent[1] && !sent[2]);
}
''')
    preserve_host_reply(path, pipes=2)
    subprocess.run(['cc','-std=c11','-Wall','-Werror',path,'-o',path.with_suffix('')],check=True)
    subprocess.run([path.with_suffix('')],check=True)
print('Nano independent half replies and Pad exclusion passed')
