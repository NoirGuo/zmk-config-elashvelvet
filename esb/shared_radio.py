"""Keep MPSL as the sole RADIO IRQ owner in the two Velvet BLE images."""
import re


def patch_radio(driver, timeslot):
    sdk = driver.read_text()
    ts = timeslot.read_text()
    # The pinned SDK exports the ESB ISR for MPSL's SIGNAL_RADIO dispatcher.
    # Leave EVT and TIMER2 attached to ESB. Even a transient RADIO reconnect
    # would replace MPSL's ISR and change its priority across slot boundaries.
    if ('void *__ptr__radio_dynamic_irq_handler = &radio_dynamic_irq_handler;' not in sdk
            or 'MPSL_TIMESLOT_SIGNAL_RADIO:' not in ts
            or 'radio_irq_handler(NULL);' not in ts):
        raise ValueError('Missing MPSL to ESB interrupt forwarding')
    for operation, count in [('ARM_IRQ_DIRECT_DYNAMIC_CONNECT', 1),
                             ('irq_connect_dynamic', 1), ('irq_disable', 1),
                             ('irq_enable', 3)]:
        pattern = rf'(?m)^[ \t]*{operation}\(ESB_RADIO_IRQ_NUMBER\b[^;]*;\n'
        sdk, removed = re.subn(pattern, '', sdk)
        if removed != count:
            raise ValueError(f'Unexpected ESB RADIO {operation} count: {removed}')
    # A late event after ESB shutdown must not disable the next BLE IRQ.
    disable = 'NVIC_DisableIRQ(RADIO_IRQn);'
    if ts.count(disable) != 1:
        raise ValueError('Unexpected timeslot IRQ cleanup')
    # The legacy static IRQ branch is compiled out by CONFIG_ESB_DYNAMIC_INTERRUPTS.
    remaining = [line.strip() for line in sdk.splitlines()
                 if 'ESB_RADIO_IRQ_NUMBER' in line or 'RADIO_IRQn' in line]
    if any(not line.startswith(('NVIC_ClearPendingIRQ(', 'IRQ_DIRECT_CONNECT('))
           for line in remaining):
        raise ValueError('Unexpected direct RADIO ownership in the SDK')
    for irq in ('ESB_EVT_IRQ_NUMBER', 'ESB_TIMER_IRQ'):
        if f'irq_connect_dynamic({irq},' not in sdk:
            raise ValueError(f'Missing ESB interrupt: {irq}')
    if ts.count('radio_irq_handler(NULL);') != 1:
        raise ValueError('Unexpected RADIO dispatcher count')
    ts = ts.replace('radio_irq_handler(NULL);',
                     'extern void velvet_radio_irq_seen(void); velvet_radio_irq_seen(); radio_irq_handler(NULL);')
    driver.write_text(sdk)
    timeslot.write_text(ts.replace(disable, '/* MPSL retains RADIO for BLE. */'))


def preserve_host_reply(driver, pipes=1):
    """Keep one unsent ACK per Velvet half across PRX grants. Exclude Pad."""
    if pipes not in (1, 2):
        raise ValueError('Expected right host or Nano')
    sdk = driver.read_text()
    def replace_once(old, new):
        nonlocal sdk
        if sdk.count(old) != 1:
            raise ValueError(f'Unexpected PRX source: {old}')
        sdk = sdk.replace(old, new)
    # The SDK retains an already transmitted head for duplicates. Do not
    # enqueue that head again as a new command. damex queues one successor
    # per ACK request. Store payload bytes, never pointers into reset FIFOs.
    replace_once('static void initialize_fifos(void)', '''#define VELVET_REPLY_PIPES %d
static struct esb_payload velvet_pending[VELVET_REPLY_PIPES];
static bool velvet_pending_valid[VELVET_REPLY_PIPES];

static void initialize_fifos(void)''' % pipes)
    replace_once('void esb_disable(void)\n{', '''void esb_disable(void)
{
    if (esb_initialized && esb_cfg.mode == ESB_MODE_PRX) {
        for (unsigned i = 0; i < VELVET_REPLY_PIPES; i++) {
            struct payload_wrap *next = ack_pl_wrap_pipe[i];
            if (next && rx_pipe_info[i].ack_payload) next = next->p_next;
            velvet_pending_valid[i] = next != NULL;
            if (next) velvet_pending[i] = *next->p_payload;
        }
    }''')
    replace_once('\tesb_initialized = true;', '''    esb_initialized = true;
    if (esb_cfg.mode == ESB_MODE_PRX) {
        for (unsigned i = 0; i < VELVET_REPLY_PIPES; i++) {
            if (velvet_pending_valid[i] && esb_write_payload(&velvet_pending[i]) == 0)
                velvet_pending_valid[i] = false;
        }
    }''')
    driver.write_text(sdk)


def repair_session(timeslot, left):
    """Serialize open -> request, including retries, on the MPSL worker."""
    from pathlib import Path
    ts = timeslot.read_text()
    start = ts.index('static void mpsl_nonpreemptible_thread(void) {')
    end = ts.index('void zmk_split_esb_timeslot_close_session(void)', start)
    worker = Path(__file__).with_name('session.inc').read_text()
    worker = f'#define VELVET_SCAN_GAP_MS {35 if left else 25}\n' + worker
    if left:
        worker = '#define VELVET_LEFT_DISCOVERY 1\n' + worker
    worker += """
static void mpsl_nonpreemptible_thread(void) {
    enum mpsl_timeslot_call call;
    for (;;) {
        if (!k_msgq_get(&mpsl_api_msgq, &call, K_FOREVER)) velvet_session_step(call);
    }
}

"""
    ts = ts[:start] + worker + ts[end:]
    # Only public open/close operations change the desired state. A worker
    # retry queued during close must not accidentally turn the session on.
    i = ts.index('    if (call == REQ_OPEN_SESSION)')
    j = ts.index('    enum mpsl_timeslot_call api_call', i)
    ts = ts[:i] + ts[j:]
    split = ts.index('void zmk_split_esb_timeslot_close_session(void)')
    prefix, ts = ts[:split], ts[split:]
    original = '    schedule_request(REQ_OPEN_SESSION);\n    schedule_request(REQ_MAKE_REQUEST);'
    if ts.count(original) != 1 or ts.count('    schedule_request(REQ_CLOSE_SESSION);') != 1:
        raise ValueError('Unexpected MPSL session lifecycle')
    ts = ts.replace(original, '    if (m_sess_open) return;\n    m_sess_open = true;\n    schedule_request(REQ_OPEN_SESSION);')
    timeslot.write_text(prefix + ts.replace('    schedule_request(REQ_CLOSE_SESSION);',
                                  '    m_sess_open = false;\n    schedule_request(REQ_CLOSE_SESSION);'))
