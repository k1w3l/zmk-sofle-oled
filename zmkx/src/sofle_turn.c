/*
 * Copyright (c) 2026 The zmkX Contributors
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT zmk_behavior_sofle_turn

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/virtual_key_position.h>
#include <zmkx/sofle.h>

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

/* sensor-rotate queues its bindings with the sensor's virtual position, so the
 * knob index (0 left, 1 right) comes back out of event.position. */
static int on_pressed(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    uint8_t sensor = ZMK_SENSOR_POSITION_FROM_VIRTUAL_KEY_POSITION(event.position);
    zmkx_encoder_invoke(sensor, binding->param1);
    return ZMK_BEHAVIOR_OPAQUE;
}

#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
static const struct behavior_parameter_value_metadata turn_values[] = {
    {.display_name = "direction",
     .type = BEHAVIOR_PARAMETER_VALUE_TYPE_RANGE,
     .range = {.min = 0, .max = 1}},
};
static const struct behavior_parameter_metadata_set turn_sets[] = {
    {.param1_values_len = 1, .param1_values = turn_values},
};
static const struct behavior_parameter_metadata turn_meta = {.sets_len = 1, .sets = turn_sets};
#endif

static const struct behavior_driver_api sofle_turn_api = {
    .binding_pressed = on_pressed,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .parameter_metadata = &turn_meta,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &sofle_turn_api);

#endif
