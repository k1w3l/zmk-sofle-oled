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
#define ZMKX_MACRO_STEPS 32
#define ZMKX_ENCODER_LAYERS 16
#define ZMKX_SENSORS 1 /* only the left knob; the proto keeps `sensor` for compatibility */

struct zmkx_macro_view {
    uint8_t count;
    struct zmkx_step steps[ZMKX_MACRO_STEPS];
};

struct zmkx_idle {
    bool keep_on;
    uint32_t usb_s;
    uint32_t ble_s;
};

void zmkx_battery_note_local(uint8_t soc);
void zmkx_battery_note_peripheral(uint8_t soc);
uint8_t zmkx_battery_left(void);
uint8_t zmkx_battery_right(void);

void zmkx_encoder_invoke(uint8_t sensor, uint32_t direction);
void zmkx_encoder_set(uint8_t layer_id, uint8_t sensor, struct zmkx_bind cw, struct zmkx_bind ccw);
struct zmkx_bind zmkx_encoder_effective(uint8_t layer_id, int layer_index, uint8_t sensor,
                                        uint32_t direction);

void zmkx_macro_set(uint8_t index, const struct zmkx_step *steps, uint8_t count);
const struct zmkx_macro_view *zmkx_macro_get(uint8_t index);
void zmkx_macro_start(uint32_t slot);

void zmkx_oled_apply(uint8_t side, uint8_t mode);
uint8_t zmkx_oled_mode(uint8_t side);

void zmkx_speed_set(uint8_t speed);
uint8_t zmkx_speed_get(void);

void zmkx_idle_get(struct zmkx_idle *idle);
void zmkx_idle_save(const struct zmkx_idle *idle);

/* Central only: global behavior calls and the inactivity timer for the lights. */
void zmkx_light_rgb(bool on);
void zmkx_light_effect(uint32_t effect);
void zmkx_light_hsb(uint32_t hue, uint32_t sat, uint32_t brt);
void zmkx_light_speed(uint8_t speed);
void zmkx_light_backlight(uint8_t brt);
void zmkx_light_refresh(void);

void zmkx_reset(void);
