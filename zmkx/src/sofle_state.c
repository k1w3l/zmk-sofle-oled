/*
 * Copyright (c) 2026 The zmkX Contributors
 * SPDX-License-Identifier: MIT
 */

#include <string.h>

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/logging/log.h>

#include <dt-bindings/zmk/keys.h>
#include <dt-bindings/zmk/pointing.h>

#include <zmk/behavior.h>
#include <zmk/battery.h>
#include <zmk/keymap.h>

#include <zmkx/sofle.h>

LOG_MODULE_REGISTER(zmkx, CONFIG_ZMK_LOG_LEVEL);

struct zmkx_encoder_slot {
    uint8_t custom;
    struct zmkx_bind cw;
    struct zmkx_bind ccw;
};

struct zmkx_persisted {
    uint32_t version;
    struct zmkx_encoder_slot enc[ZMKX_ENCODER_LAYERS];
    struct zmkx_macro_view mac[ZMKX_MACRO_SLOTS];
    uint8_t oled[2];
    uint8_t speed;
};

static struct zmkx_persisted store;
static uint8_t left_bat = 255;
static uint8_t right_bat = 255;

static struct {
    uint8_t slot;
    uint8_t step;
    struct zmkx_macro_view macro;
    struct k_work_delayable work;
} player;

static void zmkx_save(void) {
    store.version = 1;
    int ret = settings_save_one("zmkx/store", &store, sizeof(store));
    if (ret) {
        LOG_WRN("settings save failed: %d", ret);
    }
}

static int zmkx_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    const char *next;
    if (!settings_name_steq(name, "store", &next) || next) {
        return -ENOENT;
    }
    if (len != sizeof(store)) {
        return 0;
    }
    int ret = read_cb(cb_arg, &store, sizeof(store));
    if (ret < 0) {
        return ret;
    }
    if (store.version != 1) {
        memset(&store, 0, sizeof(store));
    }
    return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(zmkx, "zmkx", NULL, zmkx_settings_set, NULL, NULL);

void zmkx_reset(void) {
    memset(&store, 0, sizeof(store));
    settings_delete("zmkx/store");
}

void zmkx_battery_note_local(uint8_t soc) { left_bat = soc; }
void zmkx_battery_note_peripheral(uint8_t soc) { right_bat = soc; }
uint8_t zmkx_battery_left(void) { return left_bat; }
uint8_t zmkx_battery_right(void) { return right_bat; }

static bool zmkx_is_left(void) {
#if IS_ENABLED(CONFIG_ZMK_SPLIT) && !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    return false;
#else
    return true;
#endif
}

static struct zmkx_bind zmkx_default_bind(int layer_index, uint32_t direction) {
    const char *name = layer_index == 1 ? "kp" : "msc";
    struct zmkx_bind bind = {0};
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS)
    bind.id = zmk_behavior_get_local_id(name);
#else
    ARG_UNUSED(name);
#endif
    if (layer_index == 1) {
        bind.p1 = direction ? C_VOL_DN : C_VOLUME_UP;
    } else {
        bind.p1 = direction ? SCRL_UP : SCRL_DOWN;
    }
    return bind;
}

struct zmkx_bind zmkx_encoder_effective(uint8_t layer_id, int layer_index, uint32_t direction) {
    if (layer_id < ZMKX_ENCODER_LAYERS && store.enc[layer_id].custom) {
        return direction ? store.enc[layer_id].ccw : store.enc[layer_id].cw;
    }
    return zmkx_default_bind(layer_index, direction);
}

static void zmkx_invoke(struct zmkx_bind bind) {
#if !IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS)
    ARG_UNUSED(bind);
    return;
#else
    const char *name = zmk_behavior_find_behavior_name_from_local_id(bind.id);
    if (!name) {
        return;
    }
    struct zmk_behavior_binding binding = {
        .behavior_dev = name,
        .param1 = bind.p1,
        .param2 = bind.p2,
    };
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS_IN_BINDINGS)
    binding.local_id = bind.id;
#endif
    struct zmk_behavior_binding_event event = {
        .position = ZMK_KEYMAP_LEN,
        .timestamp = k_uptime_get(),
    };
    zmk_behavior_invoke_binding(&binding, event, true);
    zmk_behavior_invoke_binding(&binding, event, false);
#endif
}

void zmkx_encoder_invoke(uint32_t direction) {
    zmk_keymap_layer_index_t index = zmk_keymap_highest_layer_active();
    uint8_t id = zmk_keymap_layer_index_to_id(index);
    zmkx_invoke(zmkx_encoder_effective(id, index, direction));
}

void zmkx_encoder_set(uint8_t layer_id, struct zmkx_bind cw, struct zmkx_bind ccw) {
    if (layer_id >= ZMKX_ENCODER_LAYERS) {
        return;
    }
    store.enc[layer_id].custom = 1;
    store.enc[layer_id].cw = cw;
    store.enc[layer_id].ccw = ccw;
    zmkx_save();
}

const struct zmkx_macro_view *zmkx_macro_get(uint8_t index) {
    if (index >= ZMKX_MACRO_SLOTS) {
        return NULL;
    }
    return &store.mac[index];
}

void zmkx_macro_set(uint8_t index, const struct zmkx_step *steps, uint8_t count) {
    if (index >= ZMKX_MACRO_SLOTS) {
        return;
    }
    if (count > ZMKX_MACRO_STEPS) {
        count = ZMKX_MACRO_STEPS;
    }
    store.mac[index].count = count;
    memset(store.mac[index].steps, 0, sizeof(store.mac[index].steps));
    if (count && steps) {
        memcpy(store.mac[index].steps, steps, count * sizeof(*steps));
    }
    zmkx_save();
}

static void zmkx_macro_work(struct k_work *work) {
    ARG_UNUSED(work);
    if (player.step >= player.macro.count) {
        return;
    }
    struct zmkx_step step = player.macro.steps[player.step++];
    if (step.usage) {
        struct zmk_behavior_binding binding = {
            .behavior_dev = "kp",
            .param1 = step.usage,
        };
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS_IN_BINDINGS)
        binding.local_id = zmk_behavior_get_local_id("kp");
#endif
        struct zmk_behavior_binding_event event = {.timestamp = k_uptime_get()};
        zmk_behavior_invoke_binding(&binding, event, true);
        zmk_behavior_invoke_binding(&binding, event, false);
    }
    uint16_t delay = step.delay_ms ? step.delay_ms : 30;
    if (player.step < player.macro.count) {
        k_work_reschedule(&player.work, K_MSEC(delay));
    }
}

void zmkx_macro_start(uint32_t slot) {
    if (slot >= ZMKX_MACRO_SLOTS || store.mac[slot].count == 0) {
        return;
    }
    player.slot = slot;
    player.step = 0;
    player.macro = store.mac[slot];
    k_work_reschedule(&player.work, K_NO_WAIT);
}

uint8_t zmkx_oled_mode(uint8_t side) { return side < 2 ? store.oled[side] : 0; }

void zmkx_speed_set(uint8_t speed) {
    store.speed = speed;
    zmkx_save();
}

uint8_t zmkx_speed_get(void) { return store.speed; }

#if IS_ENABLED(CONFIG_ZMK_DISPLAY) && IS_ENABLED(CONFIG_LVGL)
#include <lvgl.h>

static lv_obj_t *badge;
static const char *const oled_names[] = {"Luna", "Bongo", "Estatico", "Off"};

static void zmkx_oled_badge(uint8_t mode) {
    if (!badge) {
        badge = lv_label_create(lv_layer_top());
        lv_obj_align(badge, LV_ALIGN_BOTTOM_MID, 0, 0);
    }
    if (mode >= 3) {
        lv_obj_add_flag(badge, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(badge, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(badge, oled_names[mode]);
}
#else
static void zmkx_oled_badge(uint8_t mode) { ARG_UNUSED(mode); }
#endif

void zmkx_oled_apply(uint8_t side, uint8_t mode) {
    if (side > 1 || mode > 3) {
        return;
    }
    if ((side == 0) != zmkx_is_left()) {
        return;
    }
    store.oled[side] = mode;
    zmkx_save();
    zmkx_oled_badge(mode);
}

static int zmkx_init(void) {
    k_work_init_delayable(&player.work, zmkx_macro_work);
#if IS_ENABLED(CONFIG_ZMK_BATTERY)
    uint8_t soc = zmk_battery_state_of_charge();
    if (zmkx_is_left()) {
        left_bat = soc;
    } else {
        right_bat = soc;
    }
#endif
    return 0;
}

SYS_INIT(zmkx_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
