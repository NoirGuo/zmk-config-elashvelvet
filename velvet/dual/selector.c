/* SPDX-License-Identifier: MIT */
#include "policy.h"
#ifdef VELVET_LEFT_DUAL
#include "left_layout.h"
#define SEL_SLOT_A_START VELVET_LEFT_SLOT_A_START
#define SEL_SLOT_A_LIMIT VELVET_LEFT_SLOT_A_LIMIT
#define SEL_SLOT_B_START VELVET_LEFT_SLOT_B_START
#define SEL_SLOT_B_LIMIT VELVET_LEFT_SLOT_B_LIMIT
#else
#define SEL_SLOT_A_START VELVET_SLOT_A_START
#define SEL_SLOT_A_LIMIT VELVET_SLOT_A_LIMIT
#define SEL_SLOT_B_START VELVET_SLOT_B_START
#define SEL_SLOT_B_LIMIT VELVET_SLOT_B_LIMIT
#endif
extern uint32_t selector_stack;
void select_image(void);
__attribute__((naked, noreturn)) void selector_reset(void) { __asm volatile("cpsid i\nb select_image"); }
__attribute__((used, section(".vectors")))
static const uintptr_t vectors[] = {(uintptr_t)&selector_stack, (uintptr_t)selector_reset};
static bool usable(const struct velvet_image_descriptor *d, unsigned mode) {
    uint32_t base = mode ? SEL_SLOT_B_START : SEL_SLOT_A_START;
    uint32_t limit = mode ? SEL_SLOT_B_LIMIT : SEL_SLOT_A_LIMIT;
    if (d->mode != mode || d->base != base || d->length < 8 || d->length > limit - base) return false;
    const uint32_t *v = (const uint32_t *)base;
    return velvet_vector_valid(v[0], v[1], base, base + d->length) &&
           velvet_crc32((const uint8_t *)base, d->length) == d->crc;
}
__attribute__((naked, noreturn)) static void jump(uint32_t base __attribute__((unused))) {
    __asm volatile("cpsid i\n"
                   "ldr r1, =0xe000e010\nmovs r2, #0\nstr r2, [r1]\n"
                   "ldr r1, =0xe000ed04\nldr r2, =0x0a000000\nstr r2, [r1]\n"
                   "ldr r1, =0xe000e180\nldr r2, =0xffffffff\nstr r2, [r1]\nstr r2, [r1, #4]\n"
                   "ldr r1, =0xe000e280\nstr r2, [r1]\nstr r2, [r1, #4]\n"
                   "ldr r1, =0xe000ed08\nstr r0, [r1]\ndsb\nisb\n"
                   "movs r3, #0\nmsr control, r3\nmsr basepri, r3\nmsr faultmask, r3\nisb\n"
                   "ldmia r0, {r1, r2}\nmsr msp, r1\n"
                   "ldr r3, =0xffffffff\nmov lr, r3\nbx r2\n");
}
/* Only the right selector uses these nRF52840 registers. No flash writes.
 * 0x6d asks the BL to bypass double-tap/DFU for this software reset only.
 * Check the cookie before requesting reset, so a failed retention write
 * cannot cause an unbounded retry. */
#define POWER_GPREGRET  (*(volatile uint32_t *)0x4000051cu)
#define POWER_GPREGRET2 (*(volatile uint32_t *)0x40000520u)
#define POWER_INTENSET  (*(volatile uint32_t *)0x40000304u)
#define USBD_PRIORITY   (*(volatile uint8_t *)(0xe000e400u + 39u))
__attribute__((noinline, noreturn)) static void launch_verified(uint32_t base) {
    enum velvet_handoff action = velvet_handoff_policy(USBD_PRIORITY, POWER_INTENSET,
                                                        POWER_GPREGRET, POWER_GPREGRET2);
    if (action == VELVET_AFTER_RESET) {
        POWER_GPREGRET2 = 0;
        if (POWER_GPREGRET == VELVET_DFU_SKIP) POWER_GPREGRET = 0;
    } else if (action == VELVET_RESET_ONCE) {
        POWER_GPREGRET2 = VELVET_HANDOFF_COOKIE;
        __asm volatile("dsb" ::: "memory");
        if (POWER_GPREGRET2 == VELVET_HANDOFF_COOKIE) {
            POWER_GPREGRET = VELVET_DFU_SKIP;
            __asm volatile("dsb" ::: "memory");
            *(volatile uint32_t *)0xe000ed0cu = 0x05fa0004u;
            __asm volatile("dsb" ::: "memory");
            for (;;) {}
        }
    }
    jump(base);
}

void select_image(void) {
    const struct velvet_image_table *table = (const void *)VELVET_SELECTOR_META;
    if (table->magic == VELVET_META_MAGIC && table->version == 1 && table->count == 2) {
        unsigned mode = velvet_read_mode((const void *)VELVET_MODE_JOURNAL, VELVET_PAGE_SIZE / 4);
        if (usable(&table->image[mode], mode)) launch_verified(table->image[mode].base);
        if (usable(&table->image[mode ^ 1u], mode ^ 1u)) launch_verified(table->image[mode ^ 1u].base);
    }
    *(volatile uint32_t *)0x4000051c = 0x57; /* Existing Rasi UF2 entry. */
    __asm volatile("dsb");
    *(volatile uint32_t *)0xe000ed0c = 0x05fa0004;
    __asm volatile("dsb");
    for (;;) {}
}
