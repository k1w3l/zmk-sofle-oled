#pragma once

#include <stdbool.h>
#include <stdint.h>

struct zmkx_bind {
    int32_t id;
    uint32_t p1;
    uint32_t p2;
};

struct zmkx_step {
    uint32_t usage;
    uint16_t delay_ms;
};

#define ZMKX_MACRO_SLOTS 8
#define ZMKX_MACRO_STEPS 16
#define ZMKX_ENCODER_LAYERS 16

struct zmkx_macro_view {
    uint8_t count;
    struct zmkx_step steps[ZMKX_MACRO_STEPS];
};

void zmkx_battery_note_local(uint8_t soc);
void zmkx_battery_note_peripheral(uint8_t soc);
uint8_t zmkx_battery_left(void);
uint8_t zmkx_battery_right(void);

void zmkx_encoder_invoke(uint32_t direction);
void zmkx_encoder_set(uint8_t layer_id, struct zmkx_bind cw, struct zmkx_bind ccw);
struct zmkx_bind zmkx_encoder_effective(uint8_t layer_id, int layer_index, uint32_t direction);

void zmkx_macro_set(uint8_t index, const struct zmkx_step *steps, uint8_t count);
const struct zmkx_macro_view *zmkx_macro_get(uint8_t index);
void zmkx_macro_start(uint32_t slot);

void zmkx_oled_apply(uint8_t side, uint8_t mode);
uint8_t zmkx_oled_mode(uint8_t side);

void zmkx_speed_set(uint8_t speed);
uint8_t zmkx_speed_get(void);
void zmkx_reset(void);
