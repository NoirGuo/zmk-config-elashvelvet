/*
 * velvet-battery-screen
 *
 * Custom ZMK status screen for the Velvet split keyboard (36-trackball branch).
 *
 * Goal: on the RIGHT hand (split central), show BOTH halves' battery levels
 * as two battery icons stacked vertically in the top-right corner, while
 * keeping every other built-in widget exactly where it was:
 *
 *   top-right (upper) : RIGHT hand (local)  battery icon  [same as built-in]
 *   top-right (lower) : LEFT  hand (peripheral) battery icon [NEW, directly below]
 *   top-left          : output status (USB / BLE profile)   [reused built-in widget]
 *   bottom-left       : output status                        [unchanged position]
 *   bottom-right      : active layer                        [reused built-in widget]
 *
 * The battery icons use the exact same LV_SYMBOL_BATTERY_* symbols and font as
 * ZMK's built-in battery_status widget, so they are visually identical in size.
 * No "L"/"R" text is shown — upper = right (local), lower = left (peripheral).
 *
 * Charging indicator: the right (local) icon shows LV_SYMBOL_CHARGE when the
 * local half is USB-powered (zmk_usb_is_powered()). The left (peripheral) icon
 * CANNOT show a charge symbol, because the fork's peripheral battery event
 * carries only source + state_of_charge (no powered/charging flag).
 *
 * This is a drop-in replacement for the built-in status screen. It defines the
 * strong symbol `zmk_display_status_screen()` (which is weak in ZMK's display
 * core), so it is selected automatically when
 * CONFIG_ZMK_DISPLAY_STATUS_SCREEN_CUSTOM=y.
 *
 * The cormoran `main+dya` fork raises `zmk_peripheral_battery_state_changed`
 * (with .source and .state_of_charge) on the central whenever a peripheral's
 * battery level is fetched over BLE (BAS). We subscribe to that event directly,
 * so we do NOT depend on any internal API signature.
 *
 * Thread safety: battery icon updates go through ZMK_DISPLAY_WIDGET_LISTENER,
 * which marshals the callback onto the display work queue (as the built-in
 * widgets do). The state cache is only written on the system work queue.
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/kernel.h>

#include <lvgl.h>

#include <zmk/display.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/battery.h>
#include <zmk/usb.h>
#include <zmk/display/widgets/output_status.h>
#include <zmk/display/widgets/layer_status.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if IS_ENABLED(CONFIG_VELVET_BATTERY_SCREEN)

#define UNKNOWN 0xFF

/* Cached battery state. Written only on the system work queue. */
static uint8_t local_level = UNKNOWN;
static uint8_t remote_level = UNKNOWN;

static lv_obj_t *battery_icon_right; /* upper : right hand (local) */
static lv_obj_t *battery_icon_left;  /* lower : left  hand (peripheral) */

struct velvet_battery_state {
    uint8_t local;
    uint8_t remote;
};

/* Maps a battery level to the same LV_SYMBOL_BATTERY_* icon the built-in
 * battery_status widget uses (thresholds copied from battery_status.c). */
static const char *battery_symbol(uint8_t level) {
    if (level > 95) {
        return LV_SYMBOL_BATTERY_FULL;
    } else if (level > 65) {
        return LV_SYMBOL_BATTERY_3;
    } else if (level > 35) {
        return LV_SYMBOL_BATTERY_2;
    } else if (level > 5) {
        return LV_SYMBOL_BATTERY_1;
    } else {
        return LV_SYMBOL_BATTERY_EMPTY;
    }
}

/* Builds "<charge?> <battery-icon>" into `out`. Mirrors the built-in
 * battery_status widget: a LV_SYMBOL_CHARGE prefix when charging. */
static void battery_icon_text(char *out, size_t out_sz, uint8_t level, bool charging) {
    out[0] = '\0';
    if (charging) {
        strncat(out, LV_SYMBOL_CHARGE " ", out_sz - strlen(out) - 1);
    }
    strncat(out, (level == UNKNOWN) ? LV_SYMBOL_BATTERY_EMPTY : battery_symbol(level),
            out_sz - strlen(out) - 1);
}

/* Runs on the display work queue. Safe to touch LVGL here.
 *
 * Charging state:
 *  - right hand (local): zmk_usb_is_powered() — exact same source the built-in
 *    battery widget uses for its charge indicator.
 *  - left hand (peripheral): NOT available — the fork's peripheral battery
 *    event carries only source + state_of_charge, no powered flag. So we never
 *    show a charge symbol for the peripheral icon. */
static void velvet_battery_update_cb(struct velvet_battery_state state) {
    char text[12];

    if (battery_icon_right != NULL) {
        battery_icon_text(text, sizeof(text), state.local, zmk_usb_is_powered());
        lv_label_set_text(battery_icon_right, text);
    }
    if (battery_icon_left != NULL) {
        battery_icon_text(text, sizeof(text), state.remote, false);
        lv_label_set_text(battery_icon_left, text);
    }
}

/* Runs on the system work queue. Captures the event into our cache.
 * NOTE: `eh` is NULL on the initial refresh (listener##_init), so we guard
 * against NULL before calling any as_* accessor (which dereferences eh). */
static struct velvet_battery_state velvet_battery_get_state(const zmk_event_t *eh) {
    if (eh == NULL) {
        local_level = zmk_battery_state_of_charge();
        return (struct velvet_battery_state){.local = local_level, .remote = remote_level};
    }

    const struct zmk_battery_state_changed *bev = as_zmk_battery_state_changed(eh);
    if (bev != NULL) {
        local_level = bev->state_of_charge;
    }

    const struct zmk_peripheral_battery_state_changed *pev =
        as_zmk_peripheral_battery_state_changed(eh);
    if (pev != NULL && pev->source == 0) {
        remote_level = pev->state_of_charge;
    }

    return (struct velvet_battery_state){.local = local_level, .remote = remote_level};
}

ZMK_DISPLAY_WIDGET_LISTENER(velvet_battery, struct velvet_battery_state,
                            velvet_battery_update_cb, velvet_battery_get_state)
ZMK_SUBSCRIPTION(velvet_battery, zmk_battery_state_changed);
ZMK_SUBSCRIPTION(velvet_battery, zmk_peripheral_battery_state_changed);
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
ZMK_SUBSCRIPTION(velvet_battery, zmk_usb_conn_state_changed);
#endif

/* ---- Custom status screen entry point (strong override of weak symbol) ---- */

lv_obj_t *zmk_display_status_screen(void) {
    lv_obj_t *screen = lv_obj_create(NULL);

    local_level = UNKNOWN;
    remote_level = UNKNOWN;

    /* Top-right (upper): right hand (local) battery icon — same spot as the
     * built-in battery widget. */
    battery_icon_right = lv_label_create(screen);
    lv_label_set_text(battery_icon_right, LV_SYMBOL_BATTERY_EMPTY);
    lv_obj_align(battery_icon_right, LV_ALIGN_TOP_RIGHT, 0, 0);

    /* Top-right (lower): left hand (peripheral) battery icon, placed directly
     * below the right-hand icon using OUT_BOTTOM_LEFT alignment (no magic pixel
     * offset). This area is empty in the built-in screen. */
    battery_icon_left = lv_label_create(screen);
    lv_label_set_text(battery_icon_left, LV_SYMBOL_BATTERY_EMPTY);
    lv_obj_align_to(battery_icon_left, battery_icon_right, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

    /* Initial icon text (with charge symbol on the local/right icon). */
    {
        char text[12];
        battery_icon_text(text, sizeof(text), local_level, zmk_usb_is_powered());
        lv_label_set_text(battery_icon_right, text);
        battery_icon_text(text, sizeof(text), remote_level, false);
        lv_label_set_text(battery_icon_left, text);
    }

    /* Output status: keep it at the original built-in position (top-left). */
#if IS_ENABLED(CONFIG_ZMK_WIDGET_OUTPUT_STATUS)
    static struct zmk_widget_output_status output_status_widget;
    zmk_widget_output_status_init(&output_status_widget, screen);
    lv_obj_align(zmk_widget_output_status_obj(&output_status_widget), LV_ALIGN_TOP_LEFT, 0, 0);
#endif

    /* Layer status: keep it at the original built-in position (bottom-left). */
#if IS_ENABLED(CONFIG_ZMK_WIDGET_LAYER_STATUS)
    static struct zmk_widget_layer_status layer_status_widget;
    zmk_widget_layer_status_init(&layer_status_widget, screen);
    lv_obj_set_style_text_font(zmk_widget_layer_status_obj(&layer_status_widget),
                               lv_theme_get_font_small(screen), LV_PART_MAIN);
    lv_obj_align(zmk_widget_layer_status_obj(&layer_status_widget), LV_ALIGN_BOTTOM_LEFT, 0, 0);
#endif

    velvet_battery_init();

    return screen;
}

#endif /* CONFIG_VELVET_BATTERY_SCREEN */
