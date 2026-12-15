/*
 * Copyright (c) 2026 The zmkX Contributors
 * SPDX-License-Identifier: MIT
 */

#include <string.h>

#include <zephyr/devicetree.h>
#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/logging/log.h>

#include <dt-bindings/zmk/keys.h>
#include <dt-bindings/zmk/pointing.h>

#include <zmk/behavior.h>
#include <zmk/battery.h>
#include <zmk/keymap.h>
#include <zmk/matrix.h>
#include <zmk/sensors.h>

#include <zmkx/sofle.h>

LOG_MODULE_REGISTER(zmkx, CONFIG_ZMK_LOG_LEVEL);

#define ZMKX_STORE_VERSION 2
#define ZMKX_DEFAULT_TIMEOUT_USB_S 600
#define ZMKX_DEFAULT_TIMEOUT_BLE_S 300

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
#define ZMKX_DEFAULT_SPEED CONFIG_ZMK_RGB_UNDERGLOW_SPD_START
#else
#define ZMKX_DEFAULT_SPEED 3
#endif

/* The matrix only has two knobs; the keymap sensor list must not outgrow the store. */
BUILD_ASSERT(ZMK_KEYMAP_SENSORS_LEN <= ZMKX_SENSORS, "zmkX stores encoders for 2 sensors");
BUILD_ASSERT(ZMK_KEYMAP_LAYERS_LEN <= ZMKX_ENCODER_LAYERS, "zmkX stores encoders for 16 layers");

struct zmkx_encoder_slot {
    uint8_t custom;
    struct zmkx_bind cw;
    struct zmkx_bind ccw;
};

struct zmkx_persisted {
    uint32_t version;
    struct zmkx_encoder_slot enc[ZMKX_ENCODER_LAYERS][ZMKX_SENSORS];
    struct zmkx_macro_view mac[ZMKX_MACRO_SLOTS];
    uint8_t oled[2];
    uint8_t speed;
    bool keep_on;
    uint32_t timeout_usb_s;
    uint32_t timeout_ble_s;
};

static struct zmkx_persisted store;

/* Colour per profile lives in its own key (zmkx/ls), so a new layout here never
 * drops the blob above. Version 1 had only the styles; version 2 appends the base
 * hue/sat. A version 1 record is shorter and is still read, with the base unset. */
#define ZMKX_LAYERS_VERSION 2

struct zmkx_layers_v1 {
    uint32_t version;
    bool layer_color;
    uint8_t count;
    struct zmkx_layer_style styles[ZMKX_LAYER_STYLES];
};

struct zmkx_layers_persisted {
    uint32_t version;
    bool layer_color;
    uint8_t count;
    struct zmkx_layer_style styles[ZMKX_LAYER_STYLES];
    bool base_known;
    uint16_t base_hue;
    uint8_t base_sat;
};

static struct zmkx_layers_persisted layers;
static struct k_work_delayable layers_save_work;

/* Bluetooth profile indicator, in its own key (zmkx/bt), so the layer and store blobs
 * never change because of it. */
#define ZMKX_BT_VERSION 1

struct zmkx_bt_persisted {
    uint32_t version;
    uint8_t indicator_led; /* ZMKX_BT_LED_OFF or 0..ZMKX_BT_LEDS-1 */
    struct zmkx_bt_style styles[ZMKX_BT_PROFILES];
};

static struct zmkx_bt_persisted bt;
static struct k_work_delayable bt_save_work;

/* Tap dance slots, in their own key (zmkx/td), read and written as a whole. The runtime
 * state (taps counted, keys held) is not stored: it lives in td_run below. td_lock
 * guards this struct and td_run against the RPC thread and the behaviour's events. */
#define ZMKX_TD_VERSION 1

struct zmkx_td_persisted {
    uint32_t version;
    struct zmkx_tapdance_view slot[ZMKX_TAPDANCE_SLOTS];
};

static struct zmkx_td_persisted td;
static K_MUTEX_DEFINE(td_lock);

/* Battery filter, one per side. The first reading after wake can read high while
 * the cells recover, so a rise is shown only once it has held for a while. Drops
 * are always shown. */
#define ZMKX_BAT_RISE_SAMPLES 3
#define ZMKX_BAT_RISE_HOLD_MS (5 * 60 * 1000)

struct zmkx_bat {
    uint8_t shown; /* UINT8_MAX or 0 until the first reading: the next one is taken at once */
    uint8_t samples;
    int64_t since;
};

static struct zmkx_bat bat_left = {.shown = UINT8_MAX};
static struct zmkx_bat bat_right = {.shown = UINT8_MAX};

static struct {
    uint8_t slot;
    uint8_t step;
    struct zmkx_macro_view macro;
    struct k_work_delayable work;
} player;

static void zmkx_save(void) {
    store.version = ZMKX_STORE_VERSION;
    int ret = settings_save_one("zmkx/store", &store, sizeof(store));
    if (ret) {
        LOG_WRN("settings save failed: %d", ret);
    }
}

static void zmkx_layers_save_work(struct k_work *work) {
    ARG_UNUSED(work);
    int ret = settings_save_one("zmkx/ls", &layers, sizeof(layers));
    if (ret) {
        LOG_WRN("layer settings save failed: %d", ret);
    }
}

static void zmkx_layers_save(void) {
    k_work_reschedule(&layers_save_work, K_MSEC(CONFIG_ZMK_SETTINGS_SAVE_DEBOUNCE));
}

static void zmkx_bt_save_work(struct k_work *work) {
    ARG_UNUSED(work);
    int ret = settings_save_one("zmkx/bt", &bt, sizeof(bt));
    if (ret) {
        LOG_WRN("bluetooth indicator save failed: %d", ret);
    }
}

static void zmkx_bt_save(void) {
    k_work_reschedule(&bt_save_work, K_MSEC(CONFIG_ZMK_SETTINGS_SAVE_DEBOUNCE));
}

/* Written at once on each set, like zmkx_save: the host expects the change to stick. */
static void zmkx_td_save(const struct zmkx_td_persisted *snap) {
    int ret = settings_save_one("zmkx/td", snap, sizeof(*snap));
    if (ret) {
        LOG_WRN("tap dance settings save failed: %d", ret);
    }
}

static void zmkx_idle_defaults(void) {
    store.keep_on = false;
    store.timeout_usb_s = ZMKX_DEFAULT_TIMEOUT_USB_S;
    store.timeout_ble_s = ZMKX_DEFAULT_TIMEOUT_BLE_S;
}

static int zmkx_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    const char *next;
    if (settings_name_steq(name, "ls", &next) && !next) {
        if (len == sizeof(layers)) {
            int ret = read_cb(cb_arg, &layers, sizeof(layers));
            return ret < 0 ? ret : 0;
        }
        if (len == sizeof(struct zmkx_layers_v1)) {
            /* Old record: keep the styles and layer_color, base stays unset. */
            struct zmkx_layers_v1 old;
            int ret = read_cb(cb_arg, &old, sizeof(old));
            if (ret < 0) {
                return ret;
            }
            memset(&layers, 0, sizeof(layers));
            layers.version = ZMKX_LAYERS_VERSION;
            layers.layer_color = old.layer_color;
            layers.count = old.count;
            memcpy(layers.styles, old.styles, sizeof(old.styles));
        }
        return 0;
    }
    if (settings_name_steq(name, "bt", &next) && !next) {
        if (len == sizeof(bt)) {
            int ret = read_cb(cb_arg, &bt, sizeof(bt));
            return ret < 0 ? ret : 0;
        }
        return 0;
    }
    if (settings_name_steq(name, "td", &next) && !next) {
        if (len == sizeof(td)) {
            int ret = read_cb(cb_arg, &td, sizeof(td));
            return ret < 0 ? ret : 0;
        }
        return 0;
    }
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
    return 0;
}

/* Runs after every key is loaded, also when none was stored. A blob from another
 * layout (old version or size) is dropped here, and the defaults apply. */
static int zmkx_settings_commit(void) {
    if (store.version != ZMKX_STORE_VERSION) {
        memset(&store, 0, sizeof(store));
        zmkx_idle_defaults();
        store.version = ZMKX_STORE_VERSION;
    }
    if (layers.version != ZMKX_LAYERS_VERSION) {
        memset(&layers, 0, sizeof(layers));
        layers.version = ZMKX_LAYERS_VERSION;
    }
    if (bt.version != ZMKX_BT_VERSION) {
        memset(&bt, 0, sizeof(bt));
        bt.version = ZMKX_BT_VERSION;
        bt.indicator_led = ZMKX_BT_LED_OFF;
    }
    if (td.version != ZMKX_TD_VERSION) {
        memset(&td, 0, sizeof(td));
        td.version = ZMKX_TD_VERSION;
    }
    for (int i = 0; i < ZMKX_TAPDANCE_SLOTS; i++) {
        if (td.slot[i].count > ZMKX_TAPDANCE_TAPS) {
            td.slot[i].count = ZMKX_TAPDANCE_TAPS;
        }
    }
    if (layers.count > ZMKX_LAYER_STYLES) {
        layers.count = ZMKX_LAYER_STYLES;
    }
    return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(zmkx, "zmkx", NULL, zmkx_settings_set, zmkx_settings_commit, NULL);

void zmkx_reset(void) {
    memset(&store, 0, sizeof(store));
    zmkx_idle_defaults();
    store.version = ZMKX_STORE_VERSION;
    settings_delete("zmkx/store");

    memset(&layers, 0, sizeof(layers));
    layers.version = ZMKX_LAYERS_VERSION;
    settings_delete("zmkx/ls");

    memset(&bt, 0, sizeof(bt));
    bt.version = ZMKX_BT_VERSION;
    bt.indicator_led = ZMKX_BT_LED_OFF;
    settings_delete("zmkx/bt");

    k_mutex_lock(&td_lock, K_FOREVER);
    memset(&td, 0, sizeof(td));
    td.version = ZMKX_TD_VERSION;
    k_mutex_unlock(&td_lock);
    settings_delete("zmkx/td");
}

bool zmkx_layer_style_find(uint8_t layer_id, struct zmkx_layer_style *out) {
    for (uint8_t i = 0; i < zmkx_layer_style_count(); i++) {
        if (layers.styles[i].layer_id == layer_id) {
            if (out) {
                *out = layers.styles[i];
            }
            return true;
        }
    }
    return false;
}

uint8_t zmkx_layer_style_count(void) {
    return layers.count > ZMKX_LAYER_STYLES ? ZMKX_LAYER_STYLES : layers.count;
}

const struct zmkx_layer_style *zmkx_layer_style_at(uint8_t index) {
    return index < zmkx_layer_style_count() ? &layers.styles[index] : NULL;
}

/* Upsert by layer id. Ids outside the keymap, or colours out of range, are refused. */
bool zmkx_layer_style_set(const struct zmkx_layer_style *style) {
    if (!style || style->layer_id >= ZMK_KEYMAP_LAYERS_LEN || style->hue > 359 || style->sat > 100) {
        return false;
    }
    for (uint8_t i = 0; i < zmkx_layer_style_count(); i++) {
        if (layers.styles[i].layer_id == style->layer_id) {
            layers.styles[i] = *style;
            zmkx_layers_save();
            return true;
        }
    }
    if (layers.count >= ZMKX_LAYER_STYLES) {
        return false;
    }
    layers.styles[layers.count++] = *style;
    zmkx_layers_save();
    return true;
}

bool zmkx_layer_color_get(void) { return layers.layer_color; }

void zmkx_layer_color_set(bool on) {
    layers.layer_color = on;
    zmkx_layers_save();
}

bool zmkx_layer_base_get(uint16_t *hue, uint8_t *sat) {
    if (!layers.base_known) {
        return false;
    }
    *hue = layers.base_hue;
    *sat = layers.base_sat;
    return true;
}

void zmkx_layer_base_set(uint16_t hue, uint8_t sat) {
    layers.base_known = true;
    layers.base_hue = hue;
    layers.base_sat = sat;
    zmkx_layers_save();
}

bool zmkx_bt_style_get(uint8_t profile, struct zmkx_bt_style *out) {
    if (profile >= ZMKX_BT_PROFILES || !out) {
        return false;
    }
    *out = bt.styles[profile];
    return true;
}

bool zmkx_bt_style_set(uint8_t profile, const struct zmkx_bt_style *style) {
    if (profile >= ZMKX_BT_PROFILES || !style || style->hue > 359 || style->sat > 100) {
        return false;
    }
    bt.styles[profile] = *style;
    zmkx_bt_save();
    return true;
}

uint8_t zmkx_bt_indicator_led(void) { return bt.indicator_led; }

bool zmkx_bt_indicator_set(uint8_t led) {
    if (led != ZMKX_BT_LED_OFF && led >= ZMKX_BT_LEDS) {
        return false;
    }
    bt.indicator_led = led;
    zmkx_bt_save();
    return true;
}

static void zmkx_bat_note(struct zmkx_bat *bat, uint8_t soc) {
    if (bat->shown == UINT8_MAX || bat->shown == 0 || soc <= bat->shown) {
        bat->shown = soc;
        bat->samples = 0;
        return;
    }
    int64_t now = k_uptime_get();
    if (bat->samples == 0) {
        bat->since = now;
    }
    bat->samples++;
    if (bat->samples >= ZMKX_BAT_RISE_SAMPLES && now - bat->since >= ZMKX_BAT_RISE_HOLD_MS) {
        bat->shown = soc;
        bat->samples = 0;
    }
}

void zmkx_battery_note_local(uint8_t soc) { zmkx_bat_note(&bat_left, soc); }
void zmkx_battery_note_peripheral(uint8_t soc) { zmkx_bat_note(&bat_right, soc); }
uint8_t zmkx_battery_left(void) { return bat_left.shown; }
uint8_t zmkx_battery_right(void) { return bat_right.shown; }

static bool zmkx_is_left(void) {
#if IS_ENABLED(CONFIG_ZMK_SPLIT) && !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    return false;
#else
    return true;
#endif
}

/* ZMK names a behavior by its devicetree device name, which is not the node label:
 * the key press node is "kp" but its device is "key_press", and "msc" is "mouse_scroll".
 * Looking up the label gave local id UINT16_MAX, so every default knob action (and
 * every macro step) was silently dropped. Resolve the names from the nodes. */
#define ZMKX_KP_DEV DEVICE_DT_NAME(DT_NODELABEL(kp))
#define ZMKX_MSC_DEV DEVICE_DT_NAME(DT_NODELABEL(msc))

static struct zmkx_bind zmkx_default_bind(int layer_index, uint32_t direction) {
    const char *name = layer_index == 1 ? ZMKX_KP_DEV : ZMKX_MSC_DEV;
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

/* Both knobs share the defaults of their layer; only custom bindings are per sensor. */
struct zmkx_bind zmkx_encoder_effective(uint8_t layer_id, int layer_index, uint8_t sensor,
                                        uint32_t direction) {
    if (layer_id < ZMKX_ENCODER_LAYERS && sensor < ZMKX_SENSORS &&
        store.enc[layer_id][sensor].custom) {
        return direction ? store.enc[layer_id][sensor].ccw : store.enc[layer_id][sensor].cw;
    }
    return zmkx_default_bind(layer_index, direction);
}

/* One edge of the behaviour bound to a local id: pressed or released. */
static void zmkx_send(struct zmkx_bind bind, bool pressed) {
#if !IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS)
    ARG_UNUSED(bind);
    ARG_UNUSED(pressed);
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
    zmk_behavior_invoke_binding(&binding, event, pressed);
#endif
}

static void zmkx_invoke(struct zmkx_bind bind) {
    zmkx_send(bind, true);
    zmkx_send(bind, false);
}

void zmkx_encoder_invoke(uint8_t sensor, uint32_t direction) {
#if IS_ENABLED(CONFIG_ZMK_SPLIT) && !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    /* keymap.c is only linked on the central. The peripheral still instantiates
     * the behavior device, so this entry must not reference those symbols. */
    ARG_UNUSED(sensor);
    ARG_UNUSED(direction);
#else
    zmk_keymap_layer_index_t index = zmk_keymap_highest_layer_active();
    uint8_t id = zmk_keymap_layer_index_to_id(index);
    zmkx_invoke(zmkx_encoder_effective(id, index, sensor, direction));
#endif
}

void zmkx_encoder_set(uint8_t layer_id, uint8_t sensor, struct zmkx_bind cw, struct zmkx_bind ccw) {
    if (layer_id >= ZMKX_ENCODER_LAYERS || sensor >= ZMKX_SENSORS) {
        return;
    }
    store.enc[layer_id][sensor].custom = 1;
    store.enc[layer_id][sensor].cw = cw;
    store.enc[layer_id][sensor].ccw = ccw;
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
            .behavior_dev = ZMKX_KP_DEV,
            .param1 = step.usage,
        };
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS_IN_BINDINGS)
        binding.local_id = zmk_behavior_get_local_id(ZMKX_KP_DEV);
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

bool zmkx_tapdance_get(uint8_t slot, struct zmkx_tapdance_view *out) {
    if (slot >= ZMKX_TAPDANCE_SLOTS || !out) {
        return false;
    }
    k_mutex_lock(&td_lock, K_FOREVER);
    *out = td.slot[slot];
    k_mutex_unlock(&td_lock);
    return true;
}

void zmkx_tapdance_set(uint8_t slot, const struct zmkx_tapdance_view *view) {
    if (slot >= ZMKX_TAPDANCE_SLOTS || !view) {
        return;
    }
    struct zmkx_tapdance_view next = *view;
    if (next.count > ZMKX_TAPDANCE_TAPS) {
        next.count = ZMKX_TAPDANCE_TAPS;
    }
    if (next.count == 0) {
        memset(next.taps, 0, sizeof(next.taps));
    }
    struct zmkx_td_persisted snap;
    k_mutex_lock(&td_lock, K_FOREVER);
    td.version = ZMKX_TD_VERSION;
    td.slot[slot] = next;
    snap = td;
    k_mutex_unlock(&td_lock);
    zmkx_td_save(&snap);
}

/* Tap dance runtime. Central only: the peripheral instantiates the behaviour but never
 * runs it, as in zmkx_encoder_invoke. At most one sequence is open at a time; a press
 * on another slot resolves the open one first. */
#if IS_ENABLED(CONFIG_ZMK_SPLIT) && !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
#define ZMKX_TD_CENTRAL 0
#else
#define ZMKX_TD_CENTRAL 1
#endif

#if ZMKX_TD_CENTRAL
#define ZMKX_TD_TERM_DEFAULT_MS 200

enum zmkx_td_fire_kind {
    ZMKX_TD_FIRE_NONE,
    ZMKX_TD_FIRE_TAP,     /* press and release */
    ZMKX_TD_FIRE_HOLD,    /* press; released later by ZMKX_TD_FIRE_RELEASE */
    ZMKX_TD_FIRE_RELEASE,
};

/* What to send to the behaviour, decided under td_lock and sent after it is released. */
struct zmkx_td_fire {
    enum zmkx_td_fire_kind kind;
    struct zmkx_bind bind;
};

static struct {
    uint8_t taps;  /* presses in the open sequence */
    uint8_t down;  /* keys of this slot still held */
    bool holding;  /* an action is pressed and waits for the last key to be released */
    struct zmkx_bind held;
} td_run[ZMKX_TAPDANCE_SLOTS];

static int td_pending = -1; /* slot whose window is open, or -1 */
static struct k_work_delayable td_work;

static void zmkx_td_fire_send(const struct zmkx_td_fire *fire) {
    switch (fire->kind) {
    case ZMKX_TD_FIRE_TAP:
        zmkx_invoke(fire->bind);
        break;
    case ZMKX_TD_FIRE_HOLD:
        zmkx_send(fire->bind, true);
        break;
    case ZMKX_TD_FIRE_RELEASE:
        zmkx_send(fire->bind, false);
        break;
    default:
        break;
    }
}

/* Closes the sequence of a slot: the action for min(taps, defined) is picked. If a key
 * of the slot is still down, that action stays pressed until the key comes up. Caller
 * holds td_lock. */
static struct zmkx_td_fire zmkx_td_resolve_locked(uint8_t slot) {
    struct zmkx_td_fire fire = {.kind = ZMKX_TD_FIRE_NONE};
    if (td_pending == slot) {
        td_pending = -1;
        k_work_cancel_delayable(&td_work);
    }
    uint8_t taps = td_run[slot].taps;
    uint8_t count = td.slot[slot].count;
    td_run[slot].taps = 0;
    if (taps == 0 || count == 0) {
        return fire;
    }
    uint8_t n = taps < count ? taps : count;
    fire.bind = td.slot[slot].taps[n - 1];
    if (td_run[slot].down > 0) {
        fire.kind = ZMKX_TD_FIRE_HOLD;
        td_run[slot].holding = true;
        td_run[slot].held = fire.bind;
    } else {
        fire.kind = ZMKX_TD_FIRE_TAP;
    }
    return fire;
}

static void zmkx_td_timeout(struct k_work *work) {
    ARG_UNUSED(work);
    struct zmkx_td_fire fire = {.kind = ZMKX_TD_FIRE_NONE};
    k_mutex_lock(&td_lock, K_FOREVER);
    if (td_pending >= 0) {
        uint8_t slot = (uint8_t)td_pending;
        td_pending = -1;
        fire = zmkx_td_resolve_locked(slot);
    }
    k_mutex_unlock(&td_lock);
    zmkx_td_fire_send(&fire);
}

void zmkx_tapdance_press(uint32_t slot) {
    if (slot >= ZMKX_TAPDANCE_SLOTS) {
        return;
    }
    struct zmkx_td_fire first = {.kind = ZMKX_TD_FIRE_NONE};
    struct zmkx_td_fire second = {.kind = ZMKX_TD_FIRE_NONE};

    k_mutex_lock(&td_lock, K_FOREVER);
    /* Another slot still open is resolved before this press counts. */
    if (td_pending >= 0 && td_pending != (int)slot) {
        first = zmkx_td_resolve_locked((uint8_t)td_pending);
    }
    if (td_run[slot].down < UINT8_MAX) {
        td_run[slot].down++;
    }
    /* While an earlier action of this slot is still held, the key only adds a holder. */
    if (!td_run[slot].holding && td.slot[slot].count > 0) {
        if (td_run[slot].taps < UINT8_MAX) {
            td_run[slot].taps++;
        }
        if (td_run[slot].taps >= td.slot[slot].count) {
            second = zmkx_td_resolve_locked((uint8_t)slot);
        } else {
            uint16_t term = td.slot[slot].term_ms ? td.slot[slot].term_ms : ZMKX_TD_TERM_DEFAULT_MS;
            td_pending = (int)slot;
            k_work_reschedule(&td_work, K_MSEC(term));
        }
    }
    k_mutex_unlock(&td_lock);

    zmkx_td_fire_send(&first);
    zmkx_td_fire_send(&second);
}

void zmkx_tapdance_release(uint32_t slot) {
    if (slot >= ZMKX_TAPDANCE_SLOTS) {
        return;
    }
    struct zmkx_td_fire fire = {.kind = ZMKX_TD_FIRE_NONE};

    k_mutex_lock(&td_lock, K_FOREVER);
    if (td_run[slot].down > 0) {
        td_run[slot].down--;
    }
    if (td_run[slot].down == 0 && td_run[slot].holding) {
        td_run[slot].holding = false;
        fire.kind = ZMKX_TD_FIRE_RELEASE;
        fire.bind = td_run[slot].held;
    }
    /* A slot still in its window with no key down is left to the timeout: it taps. */
    k_mutex_unlock(&td_lock);

    zmkx_td_fire_send(&fire);
}
#else
void zmkx_tapdance_press(uint32_t slot) { ARG_UNUSED(slot); }
void zmkx_tapdance_release(uint32_t slot) { ARG_UNUSED(slot); }
#endif

uint8_t zmkx_oled_mode(uint8_t side) { return side < 2 ? store.oled[side] : 0; }

void zmkx_speed_set(uint8_t speed) {
    store.speed = speed;
    zmkx_save();
}

uint8_t zmkx_speed_get(void) { return store.speed ? store.speed : ZMKX_DEFAULT_SPEED; }

void zmkx_idle_get(struct zmkx_idle *idle) {
    idle->keep_on = store.keep_on;
    idle->usb_s = store.timeout_usb_s;
    idle->ble_s = store.timeout_ble_s;
}

void zmkx_idle_save(const struct zmkx_idle *idle) {
    store.keep_on = idle->keep_on;
    store.timeout_usb_s = idle->usb_s;
    store.timeout_ble_s = idle->ble_s;
    zmkx_save();
}

/* The mode is stored for the host. This library does not inherit the LVGL
 * include path, and a label on the panel is not the nice_oled animation. */
static void zmkx_oled_badge(uint8_t mode) { ARG_UNUSED(mode); }

void zmkx_oled_apply(uint8_t side, uint8_t mode) {
    if (side > 1 || mode > 3) {
        return;
    }
    /* Both halves store both sides: the central answers sofle_get from its own
     * store, and the behaviour is global, so it also runs on the peripheral. The
     * badge is drawn only on the half that owns the side. */
    store.oled[side] = mode;
    zmkx_save();
    if ((side == 0) == zmkx_is_left()) {
        zmkx_oled_badge(mode);
    }
}

static int zmkx_init(void) {
    k_work_init_delayable(&player.work, zmkx_macro_work);
    k_work_init_delayable(&layers_save_work, zmkx_layers_save_work);
    k_work_init_delayable(&bt_save_work, zmkx_bt_save_work);
#if ZMKX_TD_CENTRAL
    k_work_init_delayable(&td_work, zmkx_td_timeout);
#endif
#if IS_ENABLED(CONFIG_ZMK_BATTERY)
    /* 0 means no reading yet: noting it would show 0% until the real one arrives. */
    uint8_t soc = zmk_battery_state_of_charge();
    if (soc > 0) {
        if (zmkx_is_left()) {
            zmkx_battery_note_local(soc);
        } else {
            zmkx_battery_note_peripheral(soc);
        }
    }
#endif
    return 0;
}

SYS_INIT(zmkx_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
