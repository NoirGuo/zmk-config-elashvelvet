"""Run the patched left or right-host MPSL callback against a simulated TIMER0."""
from pathlib import Path
import subprocess
import sys
import tempfile

ts = Path(sys.argv[1]).resolve()
host = sys.argv[2:] == ["host"]
STUB = r"""
#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int atomic_t, atomic_val_t;
#define atomic_get(p) (*(p))
#define atomic_inc(p) ((*(p))++)
static inline int atomic_set(int *p, int v) { int old = *p; *p = v; return old; }
#define LOG_MODULE_REGISTER(...)
#define LOG_DBG(...) ((void)0)
#define LOG_WRN(...) ((void)0)
#define LOG_ERR(...) ((void)0)
#define printk(...) ((void)0)
#define IS_ENABLED(x) 0
#define K_MSGQ_DEFINE(n, size, max, align) static int n
#define K_THREAD_DEFINE(...) extern int unused_thread
#define K_SEM_DEFINE(n, a, b) int n
#define K_NO_WAIT 0
#define K_FOREVER -1
#define K_MSEC(x) (x)
static int queued;
static inline int k_msgq_put(int *q, void *p, int t) { (void)q; (void)p; (void)t; queued++; return 0; }
static inline int k_msgq_get(int *q, void *p, int t) { (void)q; (void)p; (void)t; return -1; }
static inline void k_sem_give(int *s) { *s = 1; }
static inline int k_sem_take(int *s, int t) { (void)s; (void)t; return 0; }
static inline void k_sleep(int t) { (void)t; }
#define NRF_ENOENT 2
#define NRF_EAGAIN 11
#define MPSL_TIMESLOT_EXTENSION_MARGIN_MIN_US 87
#define MPSL_TIMESLOT_REQ_TYPE_EARLIEST 1
#define MPSL_TIMESLOT_HFCLK_CFG_XTAL_GUARANTEED 0
#define MPSL_TIMESLOT_PRIORITY_NORMAL 1
enum { MPSL_TIMESLOT_SIGNAL_START, MPSL_TIMESLOT_SIGNAL_TIMER0, MPSL_TIMESLOT_SIGNAL_RADIO,
    MPSL_TIMESLOT_SIGNAL_EXTEND_FAILED, MPSL_TIMESLOT_SIGNAL_EXTEND_SUCCEEDED, MPSL_TIMESLOT_SIGNAL_BLOCKED,
    MPSL_TIMESLOT_SIGNAL_CANCELLED, MPSL_TIMESLOT_SIGNAL_SESSION_IDLE, MPSL_TIMESLOT_SIGNAL_INVALID_RETURN,
    MPSL_TIMESLOT_SIGNAL_SESSION_CLOSED, MPSL_TIMESLOT_SIGNAL_OVERSTAYED };
enum { MPSL_TIMESLOT_SIGNAL_ACTION_NONE, MPSL_TIMESLOT_SIGNAL_ACTION_EXTEND,
    MPSL_TIMESLOT_SIGNAL_ACTION_END, MPSL_TIMESLOT_SIGNAL_ACTION_REQUEST };
typedef uint8_t mpsl_timeslot_session_id_t;
typedef struct { int request_type; struct { struct { int hfclk, priority; uint32_t length_us, timeout_us; } earliest; } params; } mpsl_timeslot_request_t;
typedef struct { int callback_action; struct { struct { mpsl_timeslot_request_t *p_next; } request; struct { uint32_t length_us; } extend; } params; } mpsl_timeslot_signal_return_param_t;
typedef mpsl_timeslot_signal_return_param_t *(*mpsl_cb)(mpsl_timeslot_session_id_t, uint32_t);
static inline int mpsl_timeslot_session_open(mpsl_cb c, uint8_t *id) { (void)c; *id = 1; return 0; }
static inline int mpsl_timeslot_session_close(uint8_t id) { (void)id; return 0; }
static inline int mpsl_timeslot_request(uint8_t id, mpsl_timeslot_request_t *r) { (void)id; (void)r; return 0; }
#define NVIC_ClearPendingIRQ(x) ((void)0)
#define NVIC_DisableIRQ(x) ((void)0)
static struct { int POWER; } radio;
#define NRF_RADIO (&radio)
#define RADIO_POWER_POWER_Disabled 0
#define RADIO_POWER_POWER_Enabled 1
#define RADIO_POWER_POWER_Pos 0
/* 32-bit timer: compare events, enabled interrupts and capture on CC3. */
static uint32_t now, cc[4], inten, events;
#define NRF_TIMER0 0
#define NRF_TIMER_BIT_WIDTH_32 0
#define nrf_timer_bit_width_set(t, w) ((void)0)
enum { NRF_TIMER_CC_CHANNEL0, NRF_TIMER_CC_CHANNEL1, NRF_TIMER_CC_CHANNEL2, NRF_TIMER_CC_CHANNEL3 };
enum { NRF_TIMER_EVENT_COMPARE0, NRF_TIMER_EVENT_COMPARE1, NRF_TIMER_EVENT_COMPARE2 };
#define NRF_TIMER_INT_COMPARE0_MASK 1u
#define NRF_TIMER_INT_COMPARE1_MASK 2u
#define NRF_TIMER_INT_COMPARE2_MASK 4u
#define NRF_TIMER_TASK_CAPTURE3 3
#define nrf_timer_cc_set(t, c, v) (cc[c] = (v))
#define nrf_timer_cc_get(t, c) (cc[c])
#define nrf_timer_int_enable(t, m) (inten |= (m))
#define nrf_timer_int_disable(t, m) (inten &= ~(m))
#define nrf_timer_event_check(t, e) ((events >> (e)) & 1u)
#define nrf_timer_event_clear(t, e) (events &= ~(1u << (e)))
#define nrf_timer_task_trigger(t, task) (cc[task] = now)
"""
MAIN = r"""
void *__ptr__radio_dynamic_irq_handler;
void velvet_radio_irq_seen(void) {} /* added by shared_radio.patch_radio */
static bool retune, active, extend_ok = true;
static unsigned served, starts, stops;
static uint32_t last_service, worst;
bool velvet_scan_gap_allowed(void) { return false; }
bool velvet_esb_pending(void) { return false; }
bool velvet_slot_active(void) { return active; }
bool velvet_grant_retune(void) { return !active || retune; }
void velvet_grant_service(void) {
    assert(active);
    served++;
    if (now - last_service > worst) worst = now - last_service;
    last_service = now;
}
static void owner(zmk_split_esb_timeslot_callback_type_t s) {
    active = s != APP_TS_STOPPED;
    if (active) { starts++; retune = false; } else stops++;
}
static int signal(uint32_t s) { return mpsl_timeslot_callback(1, s)->callback_action; }
static void start(void) {
    now = events = inten = 0;
    memset(cc, 255, sizeof(cc));
    assert(signal(MPSL_TIMESLOT_SIGNAL_START) == MPSL_TIMESLOT_SIGNAL_ACTION_NONE);
    last_service = 0;
}
/* Returns the first action that ends the grant, or -1 at the time limit. */
static int run(uint32_t until) {
    for (; now < until; now++) {
        for (int c = 0; c < 3; c++) if (cc[c] == now) events |= 1u << c;
        unsigned loops = 0;
        while (events & inten) {
            assert(++loops < 5); /* no interrupt storm */
            int action = signal(MPSL_TIMESLOT_SIGNAL_TIMER0);
            if (action == MPSL_TIMESLOT_SIGNAL_ACTION_EXTEND)
                assert(signal(extend_ok ? MPSL_TIMESLOT_SIGNAL_EXTEND_SUCCEEDED :
                              MPSL_TIMESLOT_SIGNAL_EXTEND_FAILED) == MPSL_TIMESLOT_SIGNAL_ACTION_NONE);
            else if (action != MPSL_TIMESLOT_SIGNAL_ACTION_NONE) return action;
        }
    }
    return -1;
}
/* Deep sleep: close at any moment of a grant, also right after an extension.
 * The grant must end soon, with the radio off and nothing left pending. */
static void check_close(void) {
    for (uint32_t at = 0; at < 30000; at += 7) {
        m_sess_open = true;
        start();
        assert(run(at) == -1);
        unsigned before = served;
        m_sess_open = false;
        assert(run(at + 20000) == MPSL_TIMESLOT_SIGNAL_ACTION_END);
        assert(now - at <= 10000 && !active && served == before && !(events & inten));
    }
}
int main(void) {
    zmk_split_esb_timeslot_init(owner);
    m_sess_open = true;
    start();
    assert(run(1000000) == -1 && starts == 1 && !stops);
    assert(worst <= 1000 && served >= 1000);
    /* A channel change ends the grant within one tick and is not repeated. */
    retune = true;
    uint32_t t = now;
    assert(run(now + 5000) == MPSL_TIMESLOT_SIGNAL_ACTION_END);
    assert(now - t <= 1000 && stops == 1 && !(events & inten));
    /* After a refused extension the radio is off and the next grant is requested. */
    start(); extend_ok = false; served = 0;
    assert(run(10000) == MPSL_TIMESLOT_SIGNAL_ACTION_REQUEST);
    assert(!active && now < 9000 && served >= 4 && served <= 6 && !(events & inten & 4u));
    extend_ok = true;
    check_close();
    puts("Left tick: 1 ms service, prompt retune, refused extension and close passed");
}
"""
HOST_MAIN = r"""
static bool scanning;
bool velvet_host_scanning(void) { return scanning; }
int main(void) {
    zmk_split_esb_timeslot_init(owner);
    m_sess_open = true;
    /* Normal use: the grant is extended without a gap. */
    start();
    assert(run(1000000) == -1 && starts == 1 && !stops && !scan_pause);
    /* Looking for the Nano: end after about 20 ms and ask for a pause. */
    scanning = true;
    start();
    assert(run(100000) == MPSL_TIMESLOT_SIGNAL_ACTION_END);
    assert(now > 15000 && now < 25000 && !active && scan_pause && !(events & inten));
    /* The count starts over in the next grant. */
    scan_pause = 0;
    start();
    assert(run(100000) == MPSL_TIMESLOT_SIGNAL_ACTION_END && now > 15000 && now < 25000 && scan_pause);
    /* A key ends the search: no more gaps. */
    scan_pause = 0; scanning = false;
    start();
    assert(run(1000000) == -1 && active && !scan_pause);
    check_close();
    puts("Right host: uninterrupted grants, and 20 ms grants only while searching passed");
}
"""
if host:
    MAIN = MAIN[:MAIN.index("int main(void) {")] + HOST_MAIN
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "stub.h").write_text(STUB)
    for name in ("zephyr/kernel.h", "zephyr/irq.h", "zephyr/sys/ring_buffer.h", "zephyr/sys/atomic.h",
                 "zephyr/logging/log.h", "hal/nrf_timer.h", "mpsl_timeslot.h", "mpsl.h"):
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_text("")
    (root / "main.c").write_text(f'#include "{ts}"\n' + MAIN)
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Werror", "-Wno-unused-function", "-Wno-unused-variable",
                    "-Wno-pointer-to-int-cast", "-I", str(root), "-I", str(ts.parent),
                    "-include", str(root / "stub.h"), str(root / "main.c"), "-o", str(root / "tick")], check=True)
    subprocess.run([root / "tick"], check=True)
