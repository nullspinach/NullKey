#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "ns_keymap.h"

#define SCREEN_W 240
#define SCREEN_H 135
#define STRIPE_H 27

typedef enum {
    IMU_MISSING = 0,
    IMU_NO_CONFIG,
    IMU_READY,
} imu_state_t;

typedef struct {
    uint8_t ch;
    uint8_t pressed;
    uint8_t fn;
    uint8_t shift;
    uint8_t ctrl;
    uint8_t alt;
} key_event_t;

/* Display (ST7789V2 on SPI3_HOST, 27px stripes) */
esp_err_t display_init(void);
esp_err_t display_stripe(int y, const uint16_t *pixels);
esp_err_t display_blackout(void);
bool display_is_blackout(void);

/* Shared internal I2C bus (I2C_NUM_1: SDA 8, SCL 9) */
void *board_i2c_bus(void);

/* Keyboard (TCA8418 at 0x34) */
esp_err_t keyboard_init(void);
bool keyboard_poll(key_event_t *out);
uint8_t keyboard_last_raw(void);

/* MicroSD (SPI2_HOST, CS 12, /sd) */
esp_err_t board_sd_mount(void);
void board_sd_unmount(void);
bool board_sd_mounted(void);

/* Battery ADC (GPIO 10, 2:1 LiPo divider; Cardputer-Adv has no CHRG/VBUS GPIO). */
typedef enum {
    BATT_DISCHARGING = 0,
    BATT_CHARGING,
    BATT_FULL,
} batt_state_t;

esp_err_t board_battery_init(void);
int board_battery_mv(void);
int board_battery_pct(void);
batt_state_t board_battery_state(bool usb_data_active);

/* BMI270 IMU (0x69; loads optional /sd/bmi270.bin for motion/drop lock) */
imu_state_t board_imu_init(void);
imu_state_t board_imu_state(void);
bool board_imu_drop_or_shake(void);

/* Onboard WS2812 RGB LED (GPIO 21 via RMT) */
esp_err_t board_led_init(void);
void board_led_rgb(uint8_t r, uint8_t g, uint8_t b);
