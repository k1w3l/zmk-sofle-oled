/*
 * Copyright (c) 2026 The zmkX Contributors
 * SPDX-License-Identifier: MIT
 */

#include <stdlib.h>

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <dt-bindings/zmk/backlight.h>
#include <dt-bindings/zmk/rgb.h>

#include <zmk/backlight.h>
#include <zmk/behavior.h>
#if IS_ENABLED(CONFIG_ZMK_BLE)
#include <zmk/ble.h>
#endif
#include <zmk/endpoints.h>
#include <zmk/event_manager.h>
#include <zmk/keymap.h>
#include <zmk/matrix.h>
#include <zmk/rgb_underglow.h>
#include <zmk/events/endpoint_changed.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/events/sensor_event.h>

#include <zmkx/sofle.h>

LOG_MODULE_DECLARE(zmkx, CONFIG_ZMK_LOG_LEVEL);

/* Lights are driven from the central. The rgb_ug and bl behaviors are GLOBAL, so
 * zmk_behavior_invoke_binding forwards each call to the peripherals (by behavior
 * name) and then runs it here too. Only the central needs this file. */
#if !IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)

#define ZMKX_HAS_RGB (IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW) && DT_NODE_EXISTS(DT_NODELABEL(rgb_ug)))
#define ZMKX_HAS_BL (IS_ENABLED(CONFIG_ZMK_BACKLIGHT) && DT_NODE_EXISTS(DT_NODELABEL(bl)))

#if ZMKX_HAS_RGB
#define ZMKX_RGB_DEV DEVICE_DT_NAME(DT_NODELABEL(rgb_ug))
#endif
#if ZMKX_HAS_BL
/* The node is named "bcklight" with label "bl", so the device name is not "bl". */
#define ZMKX_BL_DEV DEVICE_DT_NAME(DT_NODELABEL(bl))
#endif

static struct k_work_delayable idle_work;
static struct k_work wake_work;
static struct k_work refresh_work;
static struct k_work layer_work;

/* Set when the timer switched the lights off; the flags remember what to restore. */
static volatile bool asleep; /* read from the input thread, written on the work queue */
static bool rgb_was_on;
static bool bl_was_on;

static void light_global(const char *dev, uint32_t param1, uint32_t param2) {
    struct zmk_behavior_binding binding = {
        .behavior_dev = dev,
        .param1 = param1,
        .param2 = param2,
    };
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS_IN_BINDINGS)
    binding.local_id = zmk_behavior_get_local_id(dev);
#endif
    struct zmk_behavior_binding_event event = {
        .position = ZMK_KEYMAP_LEN,
        .timestamp = k_uptime_get(),
    };
    zmk_behavior_invoke_binding(&binding, event, true);
}

/* Colour per profile. `base` is the user's Lighting hue/sat, the colour used when no
 * profile style applies. It is the stored base when there is one (it survives reboot;
 * ZMK's own colour does not, since by then it may hold a profile colour). Without one,
 * it is read from ZMK's current colour, before this file changes that colour. `sent`
 * is the last colour this file sent, so a layer change that keeps the same colour
 * sends nothing. */
static struct {
    bool known;
    uint32_t hue;
    uint32_t sat;
} base;

static struct {
    bool valid;
    uint32_t hue;
    uint32_t sat;
} sent;

static void base_ensure(void) {
    if (base.known) {
        return;
    }
    uint16_t hue = 0;
    uint8_t sat = 0;
    base.known = true;
    if (zmkx_layer_base_get(&hue, &sat)) {
        base.hue = hue;
        base.sat = sat;
        return;
    }
#if ZMKX_HAS_RGB
    struct zmk_led_hsb cur = zmk_rgb_underglow_calc_hue(0);
    base.hue = cur.h;
    base.sat = cur.s;
#endif
}

void zmkx_light_base(uint32_t hue, uint32_t sat) {
    base.known = true;
    base.hue = hue & 0xFFFF;
    base.sat = sat & 0xFF;
    zmkx_layer_base_set((uint16_t)base.hue, (uint8_t)base.sat);
    sent.valid = false;
}

void zmkx_light_base_get(uint32_t *hue, uint32_t *sat) {
    base_ensure();
    *hue = base.hue;
    *sat = base.sat;
}

/* Walks the active layers from the highest index down and takes the first one that is
 * a profile. Layer id 0 is always a profile and always active, so the walk ends there
 * at the latest. Styles of ids that are not in the keymap order are never reached,
 * because only ids from the order are visited. On return, *styled says whether that
 * layer has a style, and *style holds it. */
static zmk_keymap_layer_id_t profile_walk(bool *styled, struct zmkx_layer_style *style) {
    *styled = false;
    for (int index = zmk_keymap_highest_layer_active(); index >= 0; index--) {
        zmk_keymap_layer_id_t id = zmk_keymap_layer_index_to_id(index);
        if (id == ZMK_KEYMAP_LAYER_ID_INVAL || !zmk_keymap_layer_active(id)) {
            continue;
        }
        struct zmkx_layer_style found;
        bool has = zmkx_layer_style_find(id, &found);
        if (id == 0 || (has && found.profile)) {
            if (has) {
                *styled = true;
                *style = found;
            }
            return id;
        }
    }
    return 0;
}

uint8_t zmkx_active_profile(void) {
    bool styled = false;
    struct zmkx_layer_style style = {0};
    return profile_walk(&styled, &style);
}

/* Runs on the work queue. */
static void color_update(void) {
#if ZMKX_HAS_RGB
    bool on = false;
    if (zmk_rgb_underglow_get_state(&on) != 0 || !on || !zmkx_layer_color_get()) {
        return;
    }

    struct zmk_led_hsb cur = zmk_rgb_underglow_calc_hue(0);
    base_ensure();

    uint32_t hue = base.hue;
    uint32_t sat = base.sat;
    bool styled = false;
    struct zmkx_layer_style style = {0};
    profile_walk(&styled, &style);
    if (styled) {
        hue = style.hue;
        sat = style.sat;
    }

    if (sent.valid && sent.hue == hue && sent.sat == sat) {
        return;
    }
    /* Same packing as RGB_COLOR_HSB(); the brightness stays the current one. */
    uint32_t packed = ((hue & 0xFFFF) << 16) | ((sat & 0xFF) << 8) | (cur.b & 0xFF);
    light_global(ZMKX_RGB_DEV, RGB_COLOR_HSB_CMD, packed);
    sent.valid = true;
    sent.hue = hue;
    sent.sat = sat;
#endif
}

static void layer_color_work(struct k_work *work) {
    ARG_UNUSED(work);
    color_update();
}

static uint32_t idle_timeout_s(void) {
    struct zmkx_idle idle;
    zmkx_idle_get(&idle);
    if (idle.keep_on) {
        return 0;
    }
#if IS_ENABLED(CONFIG_ZMK_BLE)
    if (zmk_endpoints_selected().transport == ZMK_TRANSPORT_BLE) {
        return idle.ble_s;
    }
#endif
    return idle.usb_s;
}

static void idle_arm(void) {
    uint32_t seconds = idle_timeout_s();
    if (seconds == 0) {
        k_work_cancel_delayable(&idle_work);
        return;
    }
    k_work_reschedule(&idle_work, K_SECONDS(seconds));
}

/* Runs on the system work queue, like the other two works, so no locking is needed. */
static void idle_expire(struct k_work *work) {
    ARG_UNUSED(work);
    if (asleep) {
        return;
    }
    bool rgb = false;
    bool bl = false;
#if ZMKX_HAS_RGB
    zmk_rgb_underglow_get_state(&rgb);
#endif
#if ZMKX_HAS_BL
    bl = zmk_backlight_is_on();
#endif
    if (!rgb && !bl) {
        return;
    }
    rgb_was_on = rgb;
    bl_was_on = bl;
    asleep = true;
    LOG_INF("lights off after inactivity");
#if ZMKX_HAS_RGB
    if (rgb) {
        light_global(ZMKX_RGB_DEV, RGB_OFF_CMD, 0);
    }
#endif
#if ZMKX_HAS_BL
    if (bl) {
        light_global(ZMKX_BL_DEV, BL_OFF_CMD, 0);
    }
#endif
}

static void wake_expire(struct k_work *work) {
    ARG_UNUSED(work);
    if (!asleep) {
        return;
    }
    asleep = false;
#if ZMKX_HAS_RGB
    if (rgb_was_on) {
        light_global(ZMKX_RGB_DEV, RGB_ON_CMD, 0);
    }
#endif
#if ZMKX_HAS_BL
    if (bl_was_on) {
        light_global(ZMKX_BL_DEV, BL_ON_CMD, 0);
    }
#endif
    idle_arm();
}

/* Settings changed or the transport switched: the user has the lights as they want. */
static void refresh_expire(struct k_work *work) {
    ARG_UNUSED(work);
    asleep = false;
    idle_arm();
    color_update();
}

void zmkx_light_refresh(void) { k_work_submit(&refresh_work); }

/* Runs on every key press and knob tick, in the input path. The wake work only has
 * something to do while the lights are off, so it is queued only then; before, every
 * key also put a no-op item on the system work queue, which the USB and endpoint
 * updates share. Nothing here touches flash. */
static void activity(void) {
    if (asleep) {
        k_work_submit(&wake_work);
    }
    idle_arm();
}

static int light_listener(const zmk_event_t *eh) {
    if (as_zmk_layer_state_changed(eh)) {
        /* Only queue the work here: the listener runs in the input path. */
        k_work_submit(&layer_work);
        return ZMK_EV_EVENT_BUBBLE;
    }
    const struct zmk_position_state_changed *pos = as_zmk_position_state_changed(eh);
    if (pos) {
        if (pos->state) {
            activity();
        }
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (as_zmk_sensor_event(eh)) {
        activity();
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (as_zmk_endpoint_changed(eh)) {
        zmkx_light_refresh();
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(zmkx_light, light_listener);
ZMK_SUBSCRIPTION(zmkx_light, zmk_position_state_changed);
ZMK_SUBSCRIPTION(zmkx_light, zmk_sensor_event);
ZMK_SUBSCRIPTION(zmkx_light, zmk_endpoint_changed);
ZMK_SUBSCRIPTION(zmkx_light, zmk_layer_state_changed);

/* Bluetooth profile indicator. rgb_underglow.c calls this on every tick (50 ms), so a
 * change of profile or output shows on the next tick. The solid effect ticks too: the
 * timer runs whenever the lights are on. The brightness is the current underglow one,
 * never below ZMKX_BT_MIN_BRT. */
#define ZMKX_BT_MIN_BRT 30

bool zmkx_underglow_indicator(uint8_t *led, struct zmk_led_hsb *hsb) {
#if ZMKX_HAS_RGB && IS_ENABLED(CONFIG_ZMK_BLE)
    uint8_t pixel = zmkx_bt_indicator_led();
    if (pixel == ZMKX_BT_LED_OFF || zmk_endpoints_selected().transport != ZMK_TRANSPORT_BLE) {
        return false;
    }
    int profile = zmk_ble_active_profile_index();
    struct zmkx_bt_style style = {0};
    if (profile < 0 || !zmkx_bt_style_get((uint8_t)profile, &style) || !style.on) {
        return false;
    }
    struct zmk_led_hsb cur = zmk_rgb_underglow_calc_hue(0);
    *led = pixel;
    hsb->h = style.hue;
    hsb->s = style.sat;
    hsb->b = cur.b < ZMKX_BT_MIN_BRT ? ZMKX_BT_MIN_BRT : cur.b;
    return true;
#else
    ARG_UNUSED(led);
    ARG_UNUSED(hsb);
    return false;
#endif
}

void zmkx_light_rgb(bool on) {
#if ZMKX_HAS_RGB
    light_global(ZMKX_RGB_DEV, on ? RGB_ON_CMD : RGB_OFF_CMD, 0);
#else
    ARG_UNUSED(on);
#endif
}

void zmkx_light_effect(uint32_t effect) {
#if ZMKX_HAS_RGB
    light_global(ZMKX_RGB_DEV, RGB_EFS_CMD, effect);
#else
    ARG_UNUSED(effect);
#endif
}

void zmkx_light_hsb(uint32_t hue, uint32_t sat, uint32_t brt) {
#if ZMKX_HAS_RGB
    /* Same packing as RGB_COLOR_HSB(): hue 16 bits, then saturation and brightness. */
    uint32_t packed = ((hue & 0xFFFF) << 16) | ((sat & 0xFF) << 8) | (brt & 0xFF);
    light_global(ZMKX_RGB_DEV, RGB_COLOR_HSB_CMD, packed);
#else
    ARG_UNUSED(hue);
    ARG_UNUSED(sat);
    ARG_UNUSED(brt);
#endif
}

/* ZMK has no absolute speed command, so step the global one and track the value. */
void zmkx_light_speed(uint8_t speed) {
#if ZMKX_HAS_RGB
    int delta = (int)speed - (int)zmkx_speed_get();
    for (int i = 0; i < abs(delta); i++) {
        light_global(ZMKX_RGB_DEV, delta > 0 ? RGB_SPI_CMD : RGB_SPD_CMD, 0);
    }
    if (delta) {
        zmkx_speed_set(speed);
    }
#else
    ARG_UNUSED(speed);
#endif
}

void zmkx_light_backlight(uint8_t brt) {
#if ZMKX_HAS_BL
    light_global(ZMKX_BL_DEV, BL_SET_CMD, brt);
#else
    ARG_UNUSED(brt);
#endif
}

static int light_init(void) {
    k_work_init_delayable(&idle_work, idle_expire);
    k_work_init(&wake_work, wake_expire);
    k_work_init(&refresh_work, refresh_expire);
    k_work_init(&layer_work, layer_color_work);
    k_work_submit(&refresh_work);
    return 0;
}

SYS_INIT(light_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

#endif /* central */
