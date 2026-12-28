"""Exercise actual patched Nano position code on the host, without Zephyr."""
import subprocess
import sys
import tempfile
from pathlib import Path

c = (Path(sys.argv[1]) / 'src/split/bluetooth/central.c').read_text()
assert c.count('nano_enqueue(&ev);') == 2
assert c.count('k_work_submit_to_queue(&split_central_split_run_q, &update_peripherals_relay_event_work);') == 2
assert 'struct relay_event_wrapper {\n    uint8_t epoch;' in c
assert 'wrapper.epoch == (uint8_t)atomic_get(&nano_epoch[wrapper.source])' in c
assert 'if (old) bt_conn_unref(old);' in c
assert 'k_work_submit(&update_peripherals_relay_event_work)' not in c
assert 'struct zmk_split_transport_central_command cmd;' not in c
logic = c[c.index('struct nano_edge {'):c.index('static struct k_spinlock nano_lock;')]
source = """
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define ZMK_SPLIT_BLE_PERIPHERAL_COUNT 3
#define POSITION_STATE_DATA_LEN 16
""" + logic + """
static bool host[3][128];
static bool drain(void) {
    struct nano_edge e;
    if (!nano_pop(&e)) return false;
    assert(e.source < 3 && e.position < 128);
    assert(host[e.source][e.position] != e.pressed);
    host[e.source][e.position] = e.pressed;
    return true;
}
int main(void) {
    // Normal overlapping taps, including the Pad's last key.
    for (int i = 0; i < 16; i++) nano_push(2, 61+i, true);
    for (int i = 0; i < 16; i++) nano_push(2, 61+i, false);
    for (int i = 0; i < 32; i++) {
        assert(drain());
        assert(host[2][61+i%16] == (i < 16));
    }
    assert(!drain());
    // A full queue cannot swallow disconnect releases or affect a held modifier.
    nano_push(0, 2, true);
    nano_push(2, 76, true);
    while (drain()) {}
    for (int i = 0; i < 32; i++) nano_push(1, i, true);
    nano_push(2, 76, false);
    for (int i = 0; i < 32; i++) nano_push(1, i, false);
    while (drain()) {}
    assert(host[0][2] && !host[2][76]);
    for (int i = 0; i < 32; i++) assert(!host[1][i]);
    bool expected[3][128] = {{false}};
    expected[0][2] = true;
    for (int i = 0; i < 50000; i++) {
        unsigned s = rand()%3, p = rand()%128;
        expected[s][p] = !expected[s][p];
        nano_push(s,p,expected[s][p]);
        if (i % 3) drain();
        if (i % 499 == 0) while (drain()) {}
    }
    while (drain()) {}
    for (int s=0; s<3; s++) for (int p=0; p<128; p++) assert(expected[s][p]==host[s][p]);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'positions'
    subprocess.run(['cc','-std=c11','-Wall','-Werror','-x','c','-','-o',exe],input=source,text=True,check=True)
    subprocess.run([exe],check=True)
print('Nano FIFO, overflow, disconnect and 50000 interleaved transitions passed')
