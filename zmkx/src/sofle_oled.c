/*
 * Copyright (c) 2026 The zmkX Contributors
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT zmk_behavior_sofle_oled

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmkx/sofle.h>

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

static int on_pressed(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    ARG_UNUSED(event);
    zmkx_oled_apply(binding->param1, binding->param2);
    return ZMK_BEHAVIOR_OPAQUE;
}

#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
static const struct behavior_parameter_value_metadata side_values[] = {
    {.display_name = "side",
     .type = BEHAVIOR_PARAMETER_VALUE_TYPE_RANGE,
     .range = {.min = 0, .max = 1}},
};
static const struct behavior_parameter_value_metadata mode_values[] = {
    {.display_name = "mode",
     .type = BEHAVIOR_PARAMETER_VALUE_TYPE_RANGE,
     .range = {.min = 0, .max = 3}},
};
static const struct behavior_parameter_metadata_set oled_sets[] = {
    {.param1_values_len = 1,
     .param1_values = side_values,
     .param2_values_len = 1,
     .param2_values = mode_values},
};
static const struct behavior_parameter_metadata oled_meta = {.sets_len = 1, .sets = oled_sets};
#endif

static const struct behavior_driver_api sofle_oled_api = {
    .locality = BEHAVIOR_LOCALITY_GLOBAL,
    .binding_pressed = on_pressed,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .parameter_metadata = &oled_meta,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &sofle_oled_api);

#endif
