/*
 * Copyright (c) 2026 The zmkX Contributors
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT zmk_behavior_sofle_tapdance

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmkx/sofle.h>

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

static int on_pressed(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    ARG_UNUSED(event);
    zmkx_tapdance_press(binding->param1);
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_released(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    ARG_UNUSED(event);
    zmkx_tapdance_release(binding->param1);
    return ZMK_BEHAVIOR_OPAQUE;
}

#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
static const struct behavior_parameter_value_metadata tapdance_values[] = {
    {.display_name = "slot",
     .type = BEHAVIOR_PARAMETER_VALUE_TYPE_RANGE,
     .range = {.min = 0, .max = ZMKX_TAPDANCE_SLOTS - 1}},
};
static const struct behavior_parameter_metadata_set tapdance_sets[] = {
    {.param1_values_len = 1, .param1_values = tapdance_values},
};
static const struct behavior_parameter_metadata tapdance_meta = {.sets_len = 1, .sets = tapdance_sets};
#endif

static const struct behavior_driver_api sofle_tapdance_api = {
    .binding_pressed = on_pressed,
    .binding_released = on_released,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .parameter_metadata = &tapdance_meta,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &sofle_tapdance_api);

#endif
