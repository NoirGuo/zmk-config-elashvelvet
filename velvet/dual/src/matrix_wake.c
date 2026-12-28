// SPDX-License-Identifier: MIT
#include <zephyr/devicetree.h>
#include <zephyr/devicetree/gpio.h>
#include <zephyr/dt-bindings/gpio/gpio.h>
#include <zephyr/kernel.h>
#include <hal/nrf_gpio.h>
#include <cmsis_core.h>

#define MATRIX DT_CHOSEN(zmk_kscan)
#define PIN(node, prop, i) \
    NRF_GPIO_PIN_MAP(DT_PROP(DT_GPIO_CTLR_BY_IDX(node, prop, i), port), \
                     DT_GPIO_PIN_BY_IDX(node, prop, i)),
#define CHECK_ROW(node, prop, i) \
    BUILD_ASSERT(DT_GPIO_FLAGS_BY_IDX(node, prop, i) == GPIO_PULL_DOWN);
#define CHECK_COL(node, prop, i) \
    BUILD_ASSERT(DT_GPIO_FLAGS_BY_IDX(node, prop, i) == GPIO_ACTIVE_HIGH);
BUILD_ASSERT(DT_NODE_HAS_COMPAT(MATRIX, zmk_kscan_gpio_matrix));
BUILD_ASSERT(DT_PROP(MATRIX, wakeup_source));
DT_FOREACH_PROP_ELEM(MATRIX, row_gpios, CHECK_ROW)
DT_FOREACH_PROP_ELEM(MATRIX, col_gpios, CHECK_COL)
static const uint8_t rows[] = { DT_FOREACH_PROP_ELEM(MATRIX, row_gpios, PIN) };
static const uint8_t cols[] = { DT_FOREACH_PROP_ELEM(MATRIX, col_gpios, PIN) };
BUILD_ASSERT(ARRAY_SIZE(rows) == 5);
BUILD_ASSERT(ARRAY_SIZE(cols) == (IS_ENABLED(CONFIG_VELVET_DUAL_LEFT) ? 7 : 6));

/* SYSTEMOFF must not cut a running radio transfer. ESB cannot stop a transmit
 * itself, and a keyboard that has just lost the Nano transmits all the time.
 * irq_lock() does not hold back the radio interrupts, so mask everything. */
static void stop_radio(void) {
    __disable_irq();
    NRF_PPI->CHENCLR = 0xffffffffu;
    NRF_RADIO->SHORTS = 0;
    NRF_RADIO->INTENCLR = 0xffffffffu;
    NRF_RADIO->TASKS_DISABLE = 1;
    /* Normally a few microseconds. Bounded, because sleep must not hang. */
    for (int i = 0; i < 1000 && NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled; ++i) k_busy_wait(1);
    NRF_RADIO->POWER = 0;
    __DSB();
}

/* Final step after device suspend, with IRQs locked until SYSTEMOFF.
 * The normal GPIO driver and kscan resume only on the next boot. */
void velvet_arm_matrix_wake(void);
__attribute__((used, noinline))
void velvet_arm_matrix_wake(void) {
    stop_radio();
    for (size_t i = 0; i < ARRAY_SIZE(cols); ++i) {
        nrf_gpio_pin_set(cols[i]);
        nrf_gpio_cfg_output(cols[i]);
    }
    for (size_t i = 0; i < ARRAY_SIZE(rows); ++i) {
        nrf_gpio_cfg_sense_input(rows[i], NRF_GPIO_PIN_PULLDOWN, NRF_GPIO_PIN_SENSE_HIGH);
        nrf_gpio_pin_latch_clear(rows[i]);
    }
    __DSB();
}
