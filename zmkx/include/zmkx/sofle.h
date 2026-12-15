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
/* ZMK underglow effects: solid, breathe, spectrum, swirl, fire, fire swirl
 * (UNDERGLOW_EFFECT_NUMBER). */
#define ZMKX_EFFECT_COUNT 6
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

/* Tap dance (zmkx/td). A slot holds up to 4 actions; taps[n - 1] runs after n taps. */
#define ZMKX_TAPDANCE_SLOTS 8
#define ZMKX_TAPDANCE_TAPS 4
struct zmkx_tapdance_view {
    uint16_t term_ms;
    uint8_t count;
    struct zmkx_bind taps[ZMKX_TAPDANCE_TAPS];
};

/* get: false when the slot does not exist. set: count 0 clears the slot; term_ms 0
 * keeps 200 ms, anything else is clamped to 50..1000 by the caller. */
bool zmkx_tapdance_get(uint8_t slot, struct zmkx_tapdance_view *out);
void zmkx_tapdance_set(uint8_t slot, const struct zmkx_tapdance_view *view);
/* Central only: the behaviour's pressed and released events. */
void zmkx_tapdance_press(uint32_t slot);
void zmkx_tapdance_release(uint32_t slot);

void zmkx_oled_apply(uint8_t side, uint8_t mode);
uint8_t zmkx_oled_mode(uint8_t side);

void zmkx_speed_set(uint8_t speed);
uint8_t zmkx_speed_get(void);

void zmkx_idle_get(struct zmkx_idle *idle);
void zmkx_idle_save(const struct zmkx_idle *idle);

/* Colour per profile. A style is kept per layer id; up to ZMKX_LAYER_STYLES of them. */
#define ZMKX_LAYER_STYLES 8
struct zmkx_layer_style {
    uint8_t layer_id;
    bool profile;
    uint16_t hue;
    uint8_t sat;
};

bool zmkx_layer_style_find(uint8_t layer_id, struct zmkx_layer_style *out);
uint8_t zmkx_layer_style_count(void);
const struct zmkx_layer_style *zmkx_layer_style_at(uint8_t index);
bool zmkx_layer_style_set(const struct zmkx_layer_style *style);
bool zmkx_layer_color_get(void);
void zmkx_layer_color_set(bool on);
/* The user's base hue/sat, stored with the layer styles (zmkx/ls). Get returns false until set. */
bool zmkx_layer_base_get(uint16_t *hue, uint8_t *sat);
void zmkx_layer_base_set(uint16_t hue, uint8_t sat);

/* Bluetooth profile indicator (zmkx/bt). One LED of the central shows the colour of the
 * active BLE profile while the output is BLE and that profile is on. */
#define ZMKX_BT_PROFILES 5
#define ZMKX_BT_LEDS 7 /* pixels 0..6 of the left half */
#define ZMKX_BT_LED_OFF UINT8_MAX
struct zmkx_bt_style {
    bool on;
    uint16_t hue;
    uint8_t sat;
};

bool zmkx_bt_style_get(uint8_t profile, struct zmkx_bt_style *out);
bool zmkx_bt_style_set(uint8_t profile, const struct zmkx_bt_style *style);
uint8_t zmkx_bt_indicator_led(void);
bool zmkx_bt_indicator_set(uint8_t led);

/* Central: called by the weak hook on each underglow tick (rgb_underglow.c). */
struct zmk_led_hsb;
bool zmkx_underglow_indicator(uint8_t *led, struct zmk_led_hsb *hsb);

/* Layer id of the active profile: the highest active layer that is a profile (id 0 is
 * always one). Also the base of the per-profile colour. */
uint8_t zmkx_active_profile(void);

/* Central only: global behavior calls and the inactivity timer for the lights. */
void zmkx_light_rgb(bool on);
void zmkx_light_effect(uint32_t effect);
void zmkx_light_hsb(uint32_t hue, uint32_t sat, uint32_t brt);
void zmkx_light_speed(uint8_t speed);
void zmkx_light_backlight(uint8_t brt);
void zmkx_light_refresh(void);
/* Lighting hue/sat as the user set them; the per-profile colour falls back to them. */
void zmkx_light_base(uint32_t hue, uint32_t sat);
void zmkx_light_base_get(uint32_t *hue, uint32_t *sat);

void zmkx_reset(void);
