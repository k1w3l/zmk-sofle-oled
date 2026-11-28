/*
 * Copyright (c) 2026 The zmkX Contributors
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk/event_manager.h>
#include <zmk/studio/rpc.h>
#include <proto/zmk/sofle.pb.h>

#include <zmk/backlight.h>
#include <zmk/ble.h>
#include <zmk/endpoints.h>
#include <zmk/keymap.h>
#include <zmk/rgb_underglow.h>
#include <zmk/behavior.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/events/position_state_changed.h>

#include <zmkx/sofle.h>

LOG_MODULE_DECLARE(zmkx, CONFIG_ZMK_LOG_LEVEL);

ZMK_RPC_SUBSYSTEM(sofle)

#define SOFLE_RESPONSE(type, ...) ZMK_RPC_RESPONSE(sofle, type, __VA_ARGS__)

static void zmkx_fill_state(zmk_sofle_State *state) {
    *state = (zmk_sofle_State)zmk_sofle_State_init_zero;
    state->has_battery = true;
    state->battery.left = zmkx_battery_left();
    state->battery.right = zmkx_battery_right();
    state->has_lighting = true;

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
    bool on = false;
    zmk_rgb_underglow_get_state(&on);
    struct zmk_led_hsb color = zmk_rgb_underglow_calc_hue(0);
    state->lighting.rgb_on = on;
    state->lighting.effect = zmk_rgb_underglow_calc_effect(0);
    state->lighting.hue = color.h;
    state->lighting.sat = color.s;
    state->lighting.brt = color.b;
#endif
#if IS_ENABLED(CONFIG_ZMK_BACKLIGHT)
    state->lighting.backlight = zmk_backlight_get_brt();
#endif
    state->lighting.speed = zmkx_speed_get();
    state->oled_left = zmkx_oled_mode(0);
    state->oled_right = zmkx_oled_mode(1);

    for (int index = 0; index < 8; index++) {
        uint8_t id = zmk_keymap_layer_index_to_id(index);
        if (id == UINT8_MAX) {
            break;
        }
        struct zmkx_bind cw = zmkx_encoder_effective(id, index, 0);
        struct zmkx_bind ccw = zmkx_encoder_effective(id, index, 1);
        zmk_sofle_EncoderBinding *slot = &state->encoders[state->encoders_count++];
        slot->layer_id = id;
        slot->cw_behavior_id = cw.id;
        slot->cw_param1 = cw.p1;
        slot->cw_param2 = cw.p2;
        slot->ccw_behavior_id = ccw.id;
        slot->ccw_param1 = ccw.p1;
        slot->ccw_param2 = ccw.p2;
    }

    for (uint8_t slot = 0; slot < ZMKX_MACRO_SLOTS && state->macros_count < 8; slot++) {
        const struct zmkx_macro_view *macro = zmkx_macro_get(slot);
        if (!macro || macro->count == 0) {
            continue;
        }
        zmk_sofle_MacroSlot *out = &state->macros[state->macros_count++];
        out->index = slot;
        out->steps_count = macro->count;
        for (uint8_t step = 0; step < macro->count && step < 16; step++) {
            out->steps[step].usage = macro->steps[step].usage;
            out->steps[step].delay_ms = macro->steps[step].delay_ms;
        }
    }

#if IS_ENABLED(CONFIG_ZMK_BLE)
    int active = zmk_ble_active_profile_index();
    uint8_t count = ZMK_BLE_PROFILE_COUNT;
    if (count > 5) {
        count = 5;
    }
    for (uint8_t profile = 0; profile < count; profile++) {
        state->profiles[state->profiles_count].index = profile;
        state->profiles[state->profiles_count].active = active == profile;
        state->profiles[state->profiles_count].connected = zmk_ble_profile_is_connected(profile);
        state->profiles_count++;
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
    zmkx_encoder_set(set->binding.layer_id, cw, ccw);
    return SOFLE_RESPONSE(sofle_set_encoder, true);
}

zmk_studio_Response sofle_set_lighting(const zmk_studio_Request *req) {
    const zmk_sofle_Lighting *light = &req->subsystem.sofle.request_type.sofle_set_lighting.lighting;
#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
    if (light->rgb_on) {
        zmk_rgb_underglow_on();
    } else {
        zmk_rgb_underglow_off();
    }
    zmk_rgb_underglow_select_effect(light->effect);
    zmk_rgb_underglow_set_hsb((struct zmk_led_hsb){.h = light->hue, .s = light->sat, .b = light->brt});
    int delta = (int)light->speed - (int)zmkx_speed_get();
    if (delta > 5) {
        delta = 5;
    } else if (delta < -5) {
        delta = -5;
    }
    if (delta) {
        zmk_rgb_underglow_change_spd(delta);
        zmkx_speed_set(zmkx_speed_get() + delta);
    }
#else
    ARG_UNUSED(light);
#endif
#if IS_ENABLED(CONFIG_ZMK_BACKLIGHT)
    zmk_backlight_set_brt(light->backlight);
#endif
    return SOFLE_RESPONSE(sofle_set_lighting, true);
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

zmk_studio_Response sofle_set_oled(const zmk_studio_Request *req) {
    const zmk_sofle_SetOledRequest *set = &req->subsystem.sofle.request_type.sofle_set_oled;
    struct zmk_behavior_binding binding = {
        .behavior_dev = "sofle_oled",
        .param1 = set->side,
        .param2 = set->mode,
    };
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS_IN_BINDINGS)
    binding.local_id = zmk_behavior_get_local_id("sofle_oled");
#endif
    struct zmk_behavior_binding_event event = {.timestamp = k_uptime_get()};
    zmk_behavior_invoke_binding(&binding, event, true);
    return SOFLE_RESPONSE(sofle_set_oled, true);
}

zmk_studio_Response sofle_soft_off(const zmk_studio_Request *req) {
    ARG_UNUSED(req);
    struct zmk_behavior_binding binding = {.behavior_dev = "soft_off"};
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS_IN_BINDINGS)
    binding.local_id = zmk_behavior_get_local_id("soft_off");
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

static int zmkx_settings_reset(void) {
    zmkx_reset();
    return 0;
}

ZMK_RPC_SUBSYSTEM_SETTINGS_RESET(sofle, zmkx_settings_reset);

static void zmkx_notify_battery(void) {
    zmk_sofle_Battery battery = zmk_sofle_Battery_init_zero;
    battery.left = zmkx_battery_left();
    battery.right = zmkx_battery_right();
    raise_zmk_studio_rpc_notification((struct zmk_studio_rpc_notification){
        .notification = ZMK_RPC_NOTIFICATION(sofle, battery, battery)});
}

static int zmkx_listener(const zmk_event_t *eh) {
    const struct zmk_battery_state_changed *local = as_zmk_battery_state_changed(eh);
    if (local) {
        zmkx_battery_note_local(local->state_of_charge);
        zmkx_notify_battery();
        return ZMK_EV_EVENT_BUBBLE;
    }
    const struct zmk_peripheral_battery_state_changed *remote =
        as_zmk_peripheral_battery_state_changed(eh);
    if (remote) {
        zmkx_battery_note_peripheral(remote->state_of_charge);
        zmkx_notify_battery();
        return ZMK_EV_EVENT_BUBBLE;
    }
    const struct zmk_position_state_changed *pos = as_zmk_position_state_changed(eh);
    if (pos) {
        zmk_sofle_KeyActivity activity = zmk_sofle_KeyActivity_init_zero;
        activity.position = pos->position;
        activity.pressed = pos->state;
        raise_zmk_studio_rpc_notification((struct zmk_studio_rpc_notification){
            .notification = ZMK_RPC_NOTIFICATION(sofle, key, activity)});
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(zmkx_studio, zmkx_listener);
ZMK_SUBSCRIPTION(zmkx_studio, zmk_battery_state_changed);
ZMK_SUBSCRIPTION(zmkx_studio, zmk_peripheral_battery_state_changed);
ZMK_SUBSCRIPTION(zmkx_studio, zmk_position_state_changed);
