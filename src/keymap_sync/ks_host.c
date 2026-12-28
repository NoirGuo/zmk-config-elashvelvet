/* SPDX-License-Identifier: MIT
 * Standalone mode: import the Nano's keymap at startup, and leave local edits
 * for the Dongle image before switching. */
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zmk/workqueue.h>
#include "ks_logic.h"
#include "ks_host.h"

static struct ks_page work_page;
static K_SEM_DEFINE(exported, 0, 1);

static void note(int result) {
    const struct ks_page *t = ks_latest();
    ks_diag[KS_D_STATE] = result;
    if (result < 0) ks_diag[KS_D_ERROR] = result;
    else ks_diag[KS_D_RUNS]++;
    ks_diag[KS_D_GEN] = t ? t->gen : 0;
    ks_diag[KS_D_LAST_MS] = k_uptime_get_32();
}
static void import(struct k_work *work) {
    ARG_UNUSED(work);
    note(ks_host_import(&ks_local, KS_PROFILE, &work_page));
}
static K_WORK_DELAYABLE_DEFINE(import_work, import);
static void export(struct k_work *work) {
    ARG_UNUSED(work);
    ks_discard();
    note(ks_host_export(&ks_local, KS_PROFILE, &work_page));
    k_sem_give(&exported);
}
static K_WORK_DEFINE(export_work, export);

void ks_before_mode_switch(void) {
    k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &export_work);
    /* Losing one sync is better than a mode switch that never happens. */
    (void)k_sem_take(&exported, K_SECONDS(3));
}
static int start(void) {
    /* After settings have loaded and the radio has started. */
    k_work_schedule_for_queue(zmk_workqueue_lowprio_work_q(), &import_work, K_SECONDS(3));
    return 0;
}
SYS_INIT(start, APPLICATION, 99);
