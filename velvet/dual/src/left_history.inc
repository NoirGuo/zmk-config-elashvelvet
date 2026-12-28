// SPDX-License-Identifier: MIT
/* Included only in the left build. Settings have loaded before link_start.
 * Persist one four-entry record per boot, never write flash on link loss. */
static struct {
    uint32_t boots;
    uint32_t cause[4];
} boot_history;
static atomic_t route_changes, link_retries, history_ready, history_error;

static int restore_boot(const char *name, size_t len, settings_read_cb read_cb, void *arg) {
    if (!name || strcmp(name, "boots")) return -ENOENT;
    if (atomic_get(&history_ready)) return 0;
    if (len != sizeof(boot_history) ||
        read_cb(arg, &boot_history, len) != (ssize_t)sizeof(boot_history)) {
        atomic_set(&history_error, 1);
        memset(&boot_history, 0, sizeof(boot_history));
    }
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(velvet_left_history, "vl_diag", NULL, restore_boot, NULL, NULL);

static void velvet_record_boot(void) {
    uint32_t cause = 0;
    int err = hwinfo_get_reset_cause(&cause);
    if (err) atomic_or(&history_error, 2);
    memmove(&boot_history.cause[1], boot_history.cause, 3 * sizeof(uint32_t));
    boot_history.cause[0] = err ? UINT32_MAX : cause;
    ++boot_history.boots;
    if (settings_save_one("vl_diag/boots", &boot_history, sizeof(boot_history))) {
        atomic_or(&history_error, 4);
    } else if (!err && hwinfo_clear_reset_cause()) {
        atomic_or(&history_error, 8);
    }
    atomic_set(&history_ready, 1);
}

/* Keep the original 12-byte ACK. Only the alternate diagnostic word changes.
 * E2..E5 = current and prior reset masks, E6 = counters, E7 = boot serial. */
uint32_t velvet_boot_diag(unsigned index);
uint32_t velvet_boot_diag(unsigned index) {
    if (!atomic_get(&history_ready)) return 0xe7ffffffu;
    if (index < 4u)
        return ((0xe2u + index) << 24) | (boot_history.cause[index] & 0xffffffu);
    if (index == 4u)
        return 0xe6000000u | ((atomic_get(&history_error) & 255u) << 16) |
               ((atomic_get(&route_changes) & 255u) << 8) | (atomic_get(&link_retries) & 255u);
    return 0xe7000000u | (boot_history.boots & 0xffffffu);
}
