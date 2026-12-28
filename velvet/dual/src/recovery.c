/* SPDX-License-Identifier: MIT */
/* Both right-hand images. A frozen host never sends the release of a held key,
 * so the computer repeats it forever, and a frozen Dongle image stays dead until
 * reset. Restart instead, and keep the reason.
 * No hardware watchdog: it would keep running into the UF2 bootloader. */
#include <string.h>
#include <zephyr/fatal.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/reboot.h>
#include <cmsis_core.h>
#include "../policy.h"

#define RECORD_MAGIC 0x564c5253u
enum { RECORD_STALL = 1, RECORD_FATAL = 2 };
struct record { uint32_t magic, kind, reason, pc, lr, work_pc, uptime, check; };
/* Survives a soft reset unless the bootloader reuses this RAM. */
__used struct record velvet_recovery_record __noinit;
static struct record previous;
static uint32_t last_beat;

static uint32_t checksum(const struct record *r) {
    return ~(r->magic ^ r->kind ^ r->reason ^ r->pc ^ r->lr ^ r->work_pc ^ r->uptime);
}
static FUNC_NORETURN void restart(uint32_t kind, uint32_t reason, uint32_t pc, uint32_t lr,
                                  uint32_t work_pc) {
    struct record *r = &velvet_recovery_record;
    *r = (struct record){.magic = RECORD_MAGIC, .kind = kind, .reason = reason, .pc = pc,
                         .lr = lr, .work_pc = work_pc, .uptime = k_uptime_get_32()};
    r->check = checksum(r);
    sys_reboot(SYS_REBOOT_COLD);
    CODE_UNREACHABLE;
}
void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf) {
    restart(RECORD_FATAL, reason, esf ? esf->basic.pc : 0, esf ? esf->basic.lr : 0, 0);
}
/* Runs in the timer interrupt, so a thread that never yields cannot stop it. */
static void check(struct k_timer *timer) {
    ARG_UNUSED(timer);
    if (!velvet_stalled(k_uptime_get_32(), last_beat)) return;
    /* Hardware frame: r0-r3, r12, lr, pc, xpsr. */
    const uint32_t *frame = (const uint32_t *)__get_PSP();
    const uint32_t *work = (const uint32_t *)k_sys_work_q.thread.callee_saved.psp;
    restart(RECORD_STALL, k_current_get() == &k_sys_work_q.thread, frame[6], frame[5],
            work ? work[6] : 0);
}
static K_TIMER_DEFINE(check_timer, check, NULL);
static void beat(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(beat_work, beat);
static void beat(struct k_work *work) {
    ARG_UNUSED(work);
    last_beat = k_uptime_get_32();
    k_work_schedule(&beat_work, K_SECONDS(1));
}
size_t velvet_recovery_read(uint8_t *out, size_t size);
size_t velvet_recovery_read(uint8_t *out, size_t size) {
    size_t length = MIN(size, sizeof(previous));
    memcpy(out, &previous, length);
    return length;
}
static int recovery_init(void) {
    struct record *r = &velvet_recovery_record;
    if (r->magic == RECORD_MAGIC && r->check == checksum(r)) previous = *r;
    memset(r, 0, sizeof(*r));
    last_beat = k_uptime_get_32();
    k_work_schedule(&beat_work, K_NO_WAIT);
    k_timer_start(&check_timer, K_SECONDS(1), K_SECONDS(1));
    return 0;
}
SYS_INIT(recovery_init, APPLICATION, 0);
