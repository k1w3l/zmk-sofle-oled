/*
 * Copyright (c) 2026 The zmkX Contributors
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/devicetree.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/bluetooth/addr.h>

#include <zmk/event_manager.h>
#include <zmk/studio/rpc.h>
#include <proto/zmk/sofle.pb.h>
#include <pb_encode.h>

#include <zmk/backlight.h>
#include <zmk/ble.h>
#include <zmk/endpoints.h>
#include <zmk/keymap.h>
#include <zmk/rgb_underglow.h>
#include <zmk/behavior.h>
#include <zmk/events/battery_state_changed.h>

#include <zmkx/sofle.h>

LOG_MODULE_DECLARE(zmkx, CONFIG_ZMK_LOG_LEVEL);

ZMK_RPC_SUBSYSTEM(sofle)

#define SOFLE_RESPONSE(type, ...) ZMK_RPC_RESPONSE(sofle, type, __VA_ARGS__)

/* Timeouts the lighting page offers; anything else is ignored. */
static bool zmkx_timeout_allowed(uint32_t seconds) {
    static const uint32_t allowed[] = {0, 30, 60, 300, 600, 900, 1800, 3600};
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        if (allowed[i] == seconds) {
            return true;
        }
    }
    return false;
}

/* Macros go out through a callback: a fixed array of 8 slots x 16 steps made
 * State, and with it every studio Response/Notification, ~1.4 KB. Those are
 * built on the stack of whichever thread raises the event. */
static bool zmkx_encode_macros(pb_ostream_t *stream, const pb_field_t *field, void *const *arg) {
    ARG_UNUSED(arg);
    for (uint8_t slot = 0; slot < ZMKX_MACRO_SLOTS; slot++) {
        const struct zmkx_macro_view *macro = zmkx_macro_get(slot);
        if (!macro || macro->count == 0) {
            continue;
        }
        zmk_sofle_MacroSlot out = zmk_sofle_MacroSlot_init_zero;
        out.index = slot;
        for (uint8_t step = 0; step < macro->count && step < ARRAY_SIZE(out.steps); step++) {
            out.steps[step].usage = macro->steps[step].usage;
            out.steps[step].delay_ms = macro->steps[step].delay_ms;
            out.steps_count++;
        }
        if (!pb_encode_tag_for_field(stream, field) ||
            !pb_encode_submessage(stream, zmk_sofle_MacroSlot_fields, &out)) {
            return false;
        }
    }
    return true;
}

/* Tap dance slots, through a callback like the macros. Only slots with an action go out. */
static bool zmkx_encode_tapdances(pb_ostream_t *stream, const pb_field_t *field, void *const *arg) {
    ARG_UNUSED(arg);
    for (uint8_t slot = 0; slot < ZMKX_TAPDANCE_SLOTS; slot++) {
        struct zmkx_tapdance_view view;
        if (!zmkx_tapdance_get(slot, &view) || view.count == 0) {
            continue;
        }
        zmk_sofle_TapDanceSlot out = zmk_sofle_TapDanceSlot_init_zero;
        out.index = slot;
        out.term_ms = view.term_ms;
        for (uint8_t tap = 0; tap < view.count && tap < ARRAY_SIZE(out.taps); tap++) {
            out.taps[tap].behavior_id = view.taps[tap].id;
            out.taps[tap].param1 = view.taps[tap].p1;
            out.taps[tap].param2 = view.taps[tap].p2;
            out.taps_count++;
        }
        if (!pb_encode_tag_for_field(stream, field) ||
            !pb_encode_submessage(stream, zmk_sofle_TapDanceSlot_fields, &out)) {
            return false;
        }
    }
    return true;
}

static void zmkx_fill_state(zmk_sofle_State *state) {
    *state = (zmk_sofle_State)zmk_sofle_State_init_zero;
    state->has_battery = true;
    state->battery.left = zmkx_battery_left();
    state->battery.right = zmkx_battery_right();
    state->has_lighting = true;
    state->sensor_count = ZMKX_SENSORS;
    state->macro_steps_max = ZMKX_MACRO_STEPS;

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
    bool on = false;
    zmk_rgb_underglow_get_state(&on);
    struct zmk_led_hsb color = zmk_rgb_underglow_calc_hue(0);
    /* With a colour per profile the live colour may be a profile's: the host gets the
     * user's base, so it is not saved back as the base. Brightness stays live. */
    uint32_t hue = color.h;
    uint32_t sat = color.s;
    if (zmkx_layer_color_get()) {
        zmkx_light_base_get(&hue, &sat);
    }
    state->lighting.rgb_on = on;
    state->lighting.effect = zmk_rgb_underglow_calc_effect(0);
    state->lighting.hue = hue;
    state->lighting.sat = sat;
    state->lighting.brt = color.b;
#endif
#if IS_ENABLED(CONFIG_ZMK_BACKLIGHT)
    state->lighting.backlight = zmk_backlight_get_brt();
#endif
    state->lighting.speed = zmkx_speed_get();
    struct zmkx_idle idle;
    zmkx_idle_get(&idle);
    state->lighting.keep_on = idle.keep_on;
    state->lighting.timeout_usb_s = idle.usb_s;
    state->lighting.timeout_ble_s = idle.ble_s;
    state->oled_left = zmkx_oled_mode(0);
    state->oled_right = zmkx_oled_mode(1);
    state->lighting.layer_color = zmkx_layer_color_get();
    state->layers_max = ZMK_KEYMAP_LAYERS_LEN;
    state->active_profile = zmkx_active_profile();
    for (uint8_t i = 0; i < zmkx_layer_style_count(); i++) {
        const struct zmkx_layer_style *style = zmkx_layer_style_at(i);
        zmk_sofle_LayerStyle *out = &state->layer_styles[state->layer_styles_count++];
        out->layer_id = style->layer_id;
        out->profile = style->profile;
        out->hue = style->hue;
        out->sat = style->sat;
    }
    for (uint8_t profile = 0; profile < ZMKX_BT_PROFILES; profile++) {
        struct zmkx_bt_style bt_style = {0};
        zmkx_bt_style_get(profile, &bt_style);
        zmk_sofle_BtStyle *out = &state->bt_styles[state->bt_styles_count++];
        out->profile = profile;
        out->on = bt_style.on;
        out->hue = bt_style.hue;
        out->sat = bt_style.sat;
    }
    state->bt_indicator_led = zmkx_bt_indicator_led();

    /* One entry per keymap layer and sensor, within the layers zmkX stores and the
     * room the State message has (encoders max_count in proto/sofle.options). */
    int layers_max = ZMK_KEYMAP_LAYERS_LEN;
    if (layers_max > ZMKX_ENCODER_LAYERS) {
        layers_max = ZMKX_ENCODER_LAYERS;
    }
    for (int index = 0; index < layers_max; index++) {
        uint8_t id = zmk_keymap_layer_index_to_id(index);
        if (id == UINT8_MAX) {
            break;
        }
        for (uint8_t sensor = 0; sensor < ZMKX_SENSORS; sensor++) {
            if (state->encoders_count >= ARRAY_SIZE(state->encoders)) {
                break;
            }
            struct zmkx_bind cw = zmkx_encoder_effective(id, index, sensor, 0);
            struct zmkx_bind ccw = zmkx_encoder_effective(id, index, sensor, 1);
            zmk_sofle_EncoderBinding *slot = &state->encoders[state->encoders_count++];
            slot->layer_id = id;
            slot->sensor = sensor;
            slot->cw_behavior_id = cw.id;
            slot->cw_param1 = cw.p1;
            slot->cw_param2 = cw.p2;
            slot->ccw_behavior_id = ccw.id;
            slot->ccw_param1 = ccw.p1;
            slot->ccw_param2 = ccw.p2;
        }
    }

    state->macros.funcs.encode = zmkx_encode_macros;
    state->tapdances.funcs.encode = zmkx_encode_tapdances;

#if IS_ENABLED(CONFIG_ZMK_BLE)
    int active = zmk_ble_active_profile_index();
    uint8_t count = ZMK_BLE_PROFILE_COUNT;
    if (count > 5) {
        count = 5;
    }
    for (uint8_t profile = 0; profile < count; profile++) {
        zmk_sofle_Profile *out = &state->profiles[state->profiles_count++];
        out->index = profile;
        out->active = active == profile;
        out->connected = zmk_ble_profile_is_connected(profile);
        out->open = zmk_ble_profile_is_open(profile);
        if (!out->open) {
            bt_addr_to_str(&zmk_ble_profile_address(profile)->a, out->address,
                           sizeof(out->address));
        }
    }
    struct zmk_endpoint_instance endpoint = zmk_endpoints_selected();
    state->output = endpoint.transport == ZMK_TRANSPORT_BLE ? 1 : 0;
#endif
}

zmk_studio_Response sofle_get_state(const zmk_studio_Request *req) {
    ARG_UNUSED(req);
    zmk_sofle_State state = zmk_sofle_State_init_zero;
    zmkx_fill_state(&state);
    return SOFLE_RESPONSE(sofle_get_state, state);
}

zmk_studio_Response sofle_set_encoder(const zmk_studio_Request *req) {
    const zmk_sofle_SetEncoderRequest *set = &req->subsystem.sofle.request_type.sofle_set_encoder;
    struct zmkx_bind cw = {.id = set->binding.cw_behavior_id,
                           .p1 = set->binding.cw_param1,
                           .p2 = set->binding.cw_param2};
    struct zmkx_bind ccw = {.id = set->binding.ccw_behavior_id,
                            .p1 = set->binding.ccw_param1,
                            .p2 = set->binding.ccw_param2};
    if (set->binding.sensor >= ZMKX_SENSORS) {
        return SOFLE_RESPONSE(sofle_set_encoder, false);
    }
    zmkx_encoder_set(set->binding.layer_id, set->binding.sensor, cw, ccw);
    return SOFLE_RESPONSE(sofle_set_encoder, true);
}

zmk_studio_Response sofle_set_lighting(const zmk_studio_Request *req) {
    const zmk_sofle_Lighting *light = &req->subsystem.sofle.request_type.sofle_set_lighting.lighting;
#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
    /* Global behaviors: the right half follows through the same call. */
    uint8_t speed = light->speed < 1 ? 1 : (light->speed > 5 ? 5 : light->speed);
    zmkx_light_rgb(light->rgb_on);
    if (light->effect < ZMKX_EFFECT_COUNT) {
        zmkx_light_effect(light->effect);
    }
    zmkx_light_hsb(light->hue, light->sat, light->brt);
    zmkx_light_base(light->hue, light->sat);
    zmkx_light_speed(speed);
#else
    ARG_UNUSED(light);
#endif
#if IS_ENABLED(CONFIG_ZMK_BACKLIGHT)
    zmkx_light_backlight(light->backlight > 100 ? 100 : light->backlight);
#endif

    struct zmkx_idle idle;
    zmkx_idle_get(&idle);
    idle.keep_on = light->keep_on;
    if (zmkx_timeout_allowed(light->timeout_usb_s)) {
        idle.usb_s = light->timeout_usb_s;
    }
    if (zmkx_timeout_allowed(light->timeout_ble_s)) {
        idle.ble_s = light->timeout_ble_s;
    }
    zmkx_idle_save(&idle);
    zmkx_layer_color_set(light->layer_color);
    zmkx_light_refresh();
    return SOFLE_RESPONSE(sofle_set_lighting, true);
}

zmk_studio_Response sofle_set_layer_style(const zmk_studio_Request *req) {
    const zmk_sofle_LayerStyle *in = &req->subsystem.sofle.request_type.sofle_set_layer_style.style;
    /* Checked on the wide fields before the narrow store types. */
    if (in->layer_id > UINT8_MAX || in->hue > 359 || in->sat > 100) {
        return SOFLE_RESPONSE(sofle_set_layer_style, false);
    }
    struct zmkx_layer_style style = {
        .layer_id = in->layer_id,
        .profile = in->profile,
        .hue = in->hue,
        .sat = in->sat,
    };
    bool ok = zmkx_layer_style_set(&style);
    if (ok) {
        zmkx_light_refresh();
    }
    return SOFLE_RESPONSE(sofle_set_layer_style, ok);
}

/* A profile is layer id 0 or a layer whose style says so. The id must also be in the
 * keymap order: a style can outlive its layer, and such an id is refused here. */
static bool zmkx_is_profile(uint8_t layer_id) {
    if (layer_id == 0) {
        return true;
    }
    struct zmkx_layer_style style = {0};
    return zmkx_layer_style_find(layer_id, &style) && style.profile;
}

static bool zmkx_in_keymap_order(uint8_t layer_id) {
    for (int index = 0; index < ZMK_KEYMAP_LAYERS_LEN; index++) {
        if (zmk_keymap_layer_index_to_id(index) == layer_id) {
            return true;
        }
    }
    return false;
}

zmk_studio_Response sofle_activate_profile(const zmk_studio_Request *req) {
    uint32_t id = req->subsystem.sofle.request_type.sofle_activate_profile;
    if (id >= ZMK_KEYMAP_LAYER_ID_INVAL || !zmkx_in_keymap_order(id) || !zmkx_is_profile(id)) {
        return SOFLE_RESPONSE(sofle_activate_profile, false);
    }
    /* The layer-changed listener re-colours the lights. */
    int err = zmk_keymap_layer_to(id);
    return SOFLE_RESPONSE(sofle_activate_profile, err == 0);
}

zmk_studio_Response sofle_get_active_profile(const zmk_studio_Request *req) {
    ARG_UNUSED(req);
    return SOFLE_RESPONSE(sofle_get_active_profile, (uint32_t)zmkx_active_profile());
}

/* The indicator colour of a Bluetooth profile. Checked on the wide fields before the
 * narrow store types. */
zmk_studio_Response sofle_set_bt_style(const zmk_studio_Request *req) {
    const zmk_sofle_BtStyle *in = &req->subsystem.sofle.request_type.sofle_set_bt_style;
    if (in->profile >= ZMKX_BT_PROFILES || in->hue > 359 || in->sat > 100) {
        return SOFLE_RESPONSE(sofle_set_bt_style, false);
    }
    struct zmkx_bt_style style = {
        .on = in->on,
        .hue = in->hue,
        .sat = in->sat,
    };
    bool ok = zmkx_bt_style_set((uint8_t)in->profile, &style);
    return SOFLE_RESPONSE(sofle_set_bt_style, ok);
}

/* LED of the Bluetooth indicator (0..6), or 255 for off. */
/* Slot 0..7. term_ms 0 keeps the 200 ms default, other values are clamped to 50..1000.
 * taps_count 0 clears the slot. */
zmk_studio_Response sofle_set_tapdance(const zmk_studio_Request *req) {
    const zmk_sofle_TapDanceSlot *in = &req->subsystem.sofle.request_type.sofle_set_tapdance.slot;
    if (in->index >= ZMKX_TAPDANCE_SLOTS) {
        return SOFLE_RESPONSE(sofle_set_tapdance, false);
    }
    struct zmkx_tapdance_view view = {0};
    uint32_t term = in->term_ms;
    if (term == 0) {
        term = 200;
    } else if (term < 50) {
        term = 50;
    } else if (term > 1000) {
        term = 1000;
    }
    view.term_ms = (uint16_t)term;
    uint8_t count = in->taps_count > ZMKX_TAPDANCE_TAPS ? ZMKX_TAPDANCE_TAPS : in->taps_count;
    for (uint8_t tap = 0; tap < count; tap++) {
        view.taps[tap].id = in->taps[tap].behavior_id;
        view.taps[tap].p1 = in->taps[tap].param1;
        view.taps[tap].p2 = in->taps[tap].param2;
    }
    view.count = count;
    zmkx_tapdance_set((uint8_t)in->index, &view);
    return SOFLE_RESPONSE(sofle_set_tapdance, true);
}

zmk_studio_Response sofle_set_bt_indicator(const zmk_studio_Request *req) {
    uint32_t led = req->subsystem.sofle.request_type.sofle_set_bt_indicator;
    if (led > UINT8_MAX) {
        return SOFLE_RESPONSE(sofle_set_bt_indicator, false);
    }
    bool ok = zmkx_bt_indicator_set((uint8_t)led);
    return SOFLE_RESPONSE(sofle_set_bt_indicator, ok);
}

zmk_studio_Response sofle_ble(const zmk_studio_Request *req) {
    const zmk_sofle_BleActionRequest *action = &req->subsystem.sofle.request_type.sofle_ble;
#if IS_ENABLED(CONFIG_ZMK_BLE)
    switch (action->action) {
    case 1:
        zmk_ble_prof_select(action->profile);
        break;
    case 2:
        if (zmk_ble_active_profile_index() != (int)action->profile) {
            zmk_ble_prof_select(action->profile);
        }
        zmk_ble_clear_bonds();
        break;
    case 3:
        zmk_ble_clear_all_bonds();
        break;
    case 4:
        zmk_endpoints_select_transport(ZMK_TRANSPORT_USB);
        break;
    case 5:
        zmk_endpoints_select_transport(ZMK_TRANSPORT_BLE);
        break;
    case 6:
        zmk_ble_prof_disconnect(action->profile);
        break;
    case 7:
        zmk_ble_prof_next();
        break;
    case 8:
        zmk_ble_prof_prev();
        break;
    default:
        break;
    }
#else
    ARG_UNUSED(action);
#endif
    zmk_sofle_State state = zmk_sofle_State_init_zero;
    zmkx_fill_state(&state);
    return SOFLE_RESPONSE(sofle_ble, state);
}

zmk_studio_Response sofle_set_macro(const zmk_studio_Request *req) {
    const zmk_sofle_MacroSlot *macro = &req->subsystem.sofle.request_type.sofle_set_macro.macro;
    struct zmkx_step steps[ZMKX_MACRO_STEPS] = {};
    uint8_t count = macro->steps_count;
    if (count > ZMKX_MACRO_STEPS) {
        count = ZMKX_MACRO_STEPS;
    }
    for (uint8_t i = 0; i < count; i++) {
        steps[i].usage = macro->steps[i].usage;
        steps[i].delay_ms = macro->steps[i].delay_ms;
    }
    zmkx_macro_set(macro->index, steps, count);
    return SOFLE_RESPONSE(sofle_set_macro, true);
}

/* Device names, not node labels (see sofle_state.c). */
#define ZMKX_OLED_DEV DEVICE_DT_NAME(DT_NODELABEL(sofle_oled))
#define ZMKX_SOFT_OFF_DEV DEVICE_DT_NAME(DT_NODELABEL(soft_off))

zmk_studio_Response sofle_set_oled(const zmk_studio_Request *req) {
    const zmk_sofle_SetOledRequest *set = &req->subsystem.sofle.request_type.sofle_set_oled;
    struct zmk_behavior_binding binding = {
        .behavior_dev = ZMKX_OLED_DEV,
        .param1 = set->side,
        .param2 = set->mode,
    };
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS_IN_BINDINGS)
    binding.local_id = zmk_behavior_get_local_id(ZMKX_OLED_DEV);
#endif
    struct zmk_behavior_binding_event event = {.timestamp = k_uptime_get()};
    zmk_behavior_invoke_binding(&binding, event, true);
    return SOFLE_RESPONSE(sofle_set_oled, true);
}

zmk_studio_Response sofle_soft_off(const zmk_studio_Request *req) {
    ARG_UNUSED(req);
    struct zmk_behavior_binding binding = {.behavior_dev = ZMKX_SOFT_OFF_DEV};
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS_IN_BINDINGS)
    binding.local_id = zmk_behavior_get_local_id(ZMKX_SOFT_OFF_DEV);
#endif
    struct zmk_behavior_binding_event event = {.timestamp = k_uptime_get()};
    zmk_behavior_invoke_binding(&binding, event, true);
    return SOFLE_RESPONSE(sofle_soft_off, true);
}

ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_get_state, ZMK_STUDIO_RPC_HANDLER_UNSECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_set_encoder, ZMK_STUDIO_RPC_HANDLER_SECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_set_lighting, ZMK_STUDIO_RPC_HANDLER_SECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_ble, ZMK_STUDIO_RPC_HANDLER_SECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_set_macro, ZMK_STUDIO_RPC_HANDLER_SECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_set_oled, ZMK_STUDIO_RPC_HANDLER_SECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_soft_off, ZMK_STUDIO_RPC_HANDLER_SECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_set_layer_style, ZMK_STUDIO_RPC_HANDLER_SECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_activate_profile, ZMK_STUDIO_RPC_HANDLER_SECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_get_active_profile, ZMK_STUDIO_RPC_HANDLER_UNSECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_set_bt_style, ZMK_STUDIO_RPC_HANDLER_SECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_set_bt_indicator, ZMK_STUDIO_RPC_HANDLER_SECURED);
ZMK_RPC_SUBSYSTEM_HANDLER(sofle, sofle_set_tapdance, ZMK_STUDIO_RPC_HANDLER_SECURED);

static int zmkx_settings_reset(void) {
    zmkx_reset();
    return 0;
}

ZMK_RPC_SUBSYSTEM_SETTINGS_RESET(sofle, zmkx_settings_reset);

/* No unsolicited RPC notifications. ZMK's RPC writer spins while its 64-byte
 * TX ring is full, so with no host reading the port a few key presses froze
 * the thread that raised the event. The host polls sofle_get_state instead. */
static int zmkx_listener(const zmk_event_t *eh) {
    const struct zmk_battery_state_changed *local = as_zmk_battery_state_changed(eh);
    if (local) {
        zmkx_battery_note_local(local->state_of_charge);
        return ZMK_EV_EVENT_BUBBLE;
    }
    const struct zmk_peripheral_battery_state_changed *remote =
        as_zmk_peripheral_battery_state_changed(eh);
    if (remote) {
        zmkx_battery_note_peripheral(remote->state_of_charge);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(zmkx_studio, zmkx_listener);
ZMK_SUBSCRIPTION(zmkx_studio, zmk_battery_state_changed);
ZMK_SUBSCRIPTION(zmkx_studio, zmk_peripheral_battery_state_changed);
