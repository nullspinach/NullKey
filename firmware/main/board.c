#include "board.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

#define RETURN_ERROR(call) do { esp_err_t _e = (call); if (_e != ESP_OK) return _e; } while (0)

static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_stripe_done;
static bool s_blackout;

static i2c_master_bus_handle_t s_i2c_bus;
static i2c_master_dev_handle_t s_kbd_dev;
static ns_key_state_t s_key_state;
static volatile uint8_t s_last_raw;

static bool s_sd_mounted;
static sdmmc_card_t *s_sd_card;

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_adc_cali;
static adc_channel_t s_batt_ch;
static bool s_batt_ok;
static int s_batt_ema_mv = -1;
static int s_batt_ref_mv = -1;
static int64_t s_batt_ref_us;
static bool s_batt_rising;

static i2c_master_dev_handle_t s_imu_dev;
static imu_state_t s_imu_state = IMU_MISSING;

static rmt_channel_handle_t s_led_chan;
static rmt_encoder_handle_t s_led_enc;
static bool s_led_ok;

static bool stripe_complete(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *data, void *ctx)
{
    (void)io;
    (void)data;
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ctx, &wake);
    return wake == pdTRUE;
}

esp_err_t display_init(void)
{
    RETURN_ERROR(gpio_set_direction(GPIO_NUM_38, GPIO_MODE_OUTPUT));
    RETURN_ERROR(gpio_set_level(GPIO_NUM_38, 0));
    s_blackout = true;
    const spi_bus_config_t bus = {
        .mosi_io_num = 35,
        .miso_io_num = -1,
        .sclk_io_num = 36,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = SCREEN_W * STRIPE_H * 2,
    };
    RETURN_ERROR(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO));
    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = 37,
        .dc_gpio_num = 34,
        .spi_mode = 0,
        .pclk_hz = 20000000,
        .trans_queue_depth = 1,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    esp_lcd_panel_io_handle_t io;
    RETURN_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI3_HOST, &io_cfg, &io));
    s_stripe_done = xSemaphoreCreateBinary();
    if (!s_stripe_done) return ESP_ERR_NO_MEM;
    const esp_lcd_panel_io_callbacks_t cbs = { .on_color_trans_done = stripe_complete };
    RETURN_ERROR(esp_lcd_panel_io_register_event_callbacks(io, &cbs, s_stripe_done));
    const esp_lcd_panel_dev_config_t cfg = {
        .reset_gpio_num = 33,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .data_endian = LCD_RGB_DATA_ENDIAN_LITTLE,
        .bits_per_pixel = 16,
    };
    RETURN_ERROR(esp_lcd_new_panel_st7789(io, &cfg, &s_panel));
    RETURN_ERROR(esp_lcd_panel_reset(s_panel));
    RETURN_ERROR(esp_lcd_panel_init(s_panel));
    RETURN_ERROR(esp_lcd_panel_swap_xy(s_panel, true));
    RETURN_ERROR(esp_lcd_panel_mirror(s_panel, true, false));
    RETURN_ERROR(esp_lcd_panel_set_gap(s_panel, 40, 53));
    RETURN_ERROR(esp_lcd_panel_invert_color(s_panel, true));
    return esp_lcd_panel_disp_on_off(s_panel, true);
}

esp_err_t display_stripe(int y, const uint16_t *pixels)
{
    RETURN_ERROR(esp_lcd_panel_draw_bitmap(s_panel, 0, y, SCREEN_W, y + STRIPE_H, pixels));
    if (xSemaphoreTake(s_stripe_done, pdMS_TO_TICKS(1000)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (y + STRIPE_H == SCREEN_H) {
        s_blackout = false;
        return gpio_set_level(GPIO_NUM_38, 1);
    }
    return ESP_OK;
}

esp_err_t display_blackout(void)
{
    s_blackout = true;
    return gpio_set_level(GPIO_NUM_38, 0);
}

bool display_is_blackout(void)
{
    return s_blackout;
}

void *board_i2c_bus(void)
{
    return (void *)s_i2c_bus;
}

static esp_err_t i2c_write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t value)
{
    const uint8_t data[] = {reg, value};
    return i2c_master_transmit(dev, data, sizeof data, 25);
}

static esp_err_t i2c_read_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *buf, size_t len)
{
    return i2c_master_transmit_receive(dev, &reg, 1, buf, len, 25);
}

esp_err_t keyboard_init(void)
{
    s_key_state = (ns_key_state_t){0};
    if (!s_i2c_bus) {
        const i2c_master_bus_config_t cfg = {
            .i2c_port = I2C_NUM_1,
            .sda_io_num = 8,
            .scl_io_num = 9,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        RETURN_ERROR(i2c_new_master_bus(&cfg, &s_i2c_bus));
    }
    const i2c_device_config_t device = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x34,
        .scl_speed_hz = 400000,
    };
    RETURN_ERROR(i2c_master_probe(s_i2c_bus, 0x34, 30));
    RETURN_ERROR(i2c_master_bus_add_device(s_i2c_bus, &device, &s_kbd_dev));
    const uint8_t init_seq[][2] = {
        {0x01, 0x00}, {0x23, 0x00}, {0x24, 0x00}, {0x25, 0x00},
        {0x20, 0xff}, {0x21, 0xff}, {0x22, 0xff},
        {0x26, 0x00}, {0x27, 0x00}, {0x28, 0x00},
        {0x1d, 0x7f}, {0x1e, 0xff}, {0x1f, 0x00},
    };
    for (size_t i = 0; i < sizeof init_seq / sizeof init_seq[0]; ++i) {
        RETURN_ERROR(i2c_write_reg(s_kbd_dev, init_seq[i][0], init_seq[i][1]));
    }
    for (int i = 0; i < 10; ++i) {
        uint8_t raw = 0;
        RETURN_ERROR(i2c_read_reg(s_kbd_dev, 0x04, &raw, 1));
        if (!raw) break;
    }
    RETURN_ERROR(i2c_write_reg(s_kbd_dev, 0x02, 0x1f));
    return i2c_write_reg(s_kbd_dev, 0x01, 0x01);
}

bool keyboard_poll(key_event_t *out)
{
    if (!s_kbd_dev || !out) return false;
    uint8_t count = 0;
    if (i2c_read_reg(s_kbd_dev, 0x03, &count, 1) != ESP_OK) return false;
    count &= 0x0f;
    while (count) {
        uint8_t raw = 0;
        if (i2c_read_reg(s_kbd_dev, 0x04, &raw, 1) != ESP_OK) return false;
        if (--count == 0) (void)i2c_write_reg(s_kbd_dev, 0x02, 0x01);
        s_last_raw = raw;
        ns_keyev_t ev = {0};
        if (!ns_key_decode(&s_key_state, raw, &ev)) continue;
        out->ch = ev.ch;
        out->pressed = ev.pressed;
        out->fn = s_key_state.fn;
        out->shift = s_key_state.shift;
        out->ctrl = s_key_state.ctrl;
        out->alt = s_key_state.alt;
        return true;
    }
    return false;
}

uint8_t keyboard_last_raw(void)
{
    return s_last_raw;
}

void board_sd_unmount(void)
{
    if (s_sd_mounted && s_sd_card) {
        (void)esp_vfs_fat_sdcard_unmount("/sd", s_sd_card);
        s_sd_card = NULL;
        s_sd_mounted = false;
    }
}

esp_err_t board_sd_mount(void)
{
    static bool spi_ready;
    if (s_sd_mounted) board_sd_unmount();
    const spi_bus_config_t bus = {
        .mosi_io_num = 14,
        .miso_io_num = 39,
        .sclk_io_num = 40,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    if (!spi_ready) {
        esp_err_t r = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
        if (r != ESP_OK && r != ESP_ERR_INVALID_STATE) return r;
        spi_ready = true;
    }
    const sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.host_id = SPI2_HOST;
    dev.gpio_cs = GPIO_NUM_12;
    const esp_vfs_fat_sdmmc_mount_config_t cfg = {
        .format_if_mount_failed = false,
        .max_files = 6,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_card_t *card = NULL;
    esp_err_t err = esp_vfs_fat_sdspi_mount("/sd", &host, &dev, &cfg, &card);
    if (err == ESP_OK) {
        s_sd_card = card;
        s_sd_mounted = true;
    } else {
        s_sd_card = NULL;
        s_sd_mounted = false;
    }
    return err;
}

bool board_sd_mounted(void)
{
    return s_sd_mounted;
}

esp_err_t board_battery_init(void)
{
    adc_unit_t unit = ADC_UNIT_1;
    RETURN_ERROR(adc_oneshot_io_to_channel(GPIO_NUM_10, &unit, &s_batt_ch));
    const adc_oneshot_unit_init_cfg_t init_cfg = { .unit_id = unit };
    RETURN_ERROR(adc_oneshot_new_unit(&init_cfg, &s_adc));
    const adc_oneshot_chan_cfg_t ch_cfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    RETURN_ERROR(adc_oneshot_config_channel(s_adc, s_batt_ch, &ch_cfg));
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    const adc_cali_curve_fitting_config_t cal_cfg = {
        .unit_id = unit,
        .chan = s_batt_ch,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    if (adc_cali_create_scheme_curve_fitting(&cal_cfg, &s_adc_cali) != ESP_OK) {
        s_adc_cali = NULL;
    }
#endif
    s_batt_ok = true;
    s_batt_ema_mv = -1;
    s_batt_ref_mv = -1;
    s_batt_ref_us = 0;
    s_batt_rising = false;
    return ESP_OK;
}

static int read_battery_mv_filtered(void)
{
    if (!s_batt_ok) return -1;
    /* Discard 4 warm-up samples so S&H capacitor settles right after cold boot / radio burst */
    for (int w = 0; w < 4; ++w) {
        int dummy = 0;
        (void)adc_oneshot_read(s_adc, s_batt_ch, &dummy);
    }
    int vals[16];
    int samples = 0;
    for (int i = 0; i < 16; ++i) {
        int raw = 0;
        if (adc_oneshot_read(s_adc, s_batt_ch, &raw) == ESP_OK) {
            int mv = 0;
            if (s_adc_cali && adc_cali_raw_to_voltage(s_adc_cali, raw, &mv) == ESP_OK) {
                vals[samples++] = mv * 2;
            } else {
                vals[samples++] = ((raw * 3100) / 4095) * 2;
            }
        }
    }
    if (!samples) return -1;
    /* Insertion sort + interquartile trimmed mean (drops bottom/top 25% load/RF spikes) */
    for (int i = 1; i < samples; ++i) {
        int key = vals[i];
        int j = i - 1;
        while (j >= 0 && vals[j] > key) {
            vals[j + 1] = vals[j];
            --j;
        }
        vals[j + 1] = key;
    }
    int lo = samples >= 8 ? samples / 4 : 0;
    int hi = samples >= 8 ? samples - lo : samples;
    int sum = 0;
    for (int i = lo; i < hi; ++i) sum += vals[i];
    int mv = sum / (hi - lo);
    /* Light EMA smoothing (fast jump if delta > 250 mV, e.g. cable plug/unplug) */
    if (s_batt_ema_mv < 0 || abs(mv - s_batt_ema_mv) > 250) {
        s_batt_ema_mv = mv;
    } else {
        s_batt_ema_mv = (s_batt_ema_mv * 3 + mv) / 4;
    }
    int64_t now = esp_timer_get_time();
    if (s_batt_ref_mv < 0) {
        s_batt_ref_mv = s_batt_ema_mv;
        s_batt_ref_us = now;
    } else if ((now - s_batt_ref_us) >= 10000000LL) {
        int delta = s_batt_ema_mv - s_batt_ref_mv;
        if (delta >= 16) s_batt_rising = true;
        else if (delta <= -14) s_batt_rising = false;
        s_batt_ref_mv = s_batt_ema_mv;
        s_batt_ref_us = now;
    }
    return s_batt_ema_mv;
}

int board_battery_mv(void)
{
    return read_battery_mv_filtered();
}

/* Piecewise 1S LiPo OCV table (accounts for flat 3.7-3.9V plateau; far better than linear). */
int board_battery_pct(void)
{
    int mv = (s_batt_ema_mv >= 0) ? s_batt_ema_mv : read_battery_mv_filtered();
    if (mv < 0) return -1;
    static const int MV_PTS[]  = { 3280, 3400, 3500, 3580, 3640, 3700, 3760, 3820, 3900, 3980, 4060, 4180 };
    static const int PCT_PTS[] = {    0,    5,   10,   20,   30,   40,   50,   60,   70,   80,   90,  100 };
    const int n = (int)(sizeof MV_PTS / sizeof MV_PTS[0]);
    if (mv <= MV_PTS[0]) return 0;
    if (mv >= MV_PTS[n - 1]) return 100;
    for (int i = 1; i < n; ++i) {
        if (mv <= MV_PTS[i]) {
            int span_mv = MV_PTS[i] - MV_PTS[i - 1];
            int span_p = PCT_PTS[i] - PCT_PTS[i - 1];
            return PCT_PTS[i - 1] + ((mv - MV_PTS[i - 1]) * span_p) / span_mv;
        }
    }
    return 100;
}

/* Cardputer-Adv has no CHRG/VBUS GPIO: combine USB data state + voltage rise slope + CV top. */
batt_state_t board_battery_state(bool usb_data_active)
{
    int mv = (s_batt_ema_mv >= 0) ? s_batt_ema_mv : read_battery_mv_filtered();
    if (mv < 0) return BATT_DISCHARGING;
    if (!usb_data_active && !s_batt_rising) return BATT_DISCHARGING;
    if (mv >= 4175) return BATT_FULL;
    return BATT_CHARGING;
}

imu_state_t board_imu_init(void)
{
    s_imu_state = IMU_MISSING;
    if (!s_i2c_bus) return s_imu_state;
    if (i2c_master_probe(s_i2c_bus, 0x69, 30) != ESP_OK) return s_imu_state;
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x69,
        .scl_speed_hz = 400000,
    };
    if (i2c_master_bus_add_device(s_i2c_bus, &cfg, &s_imu_dev) != ESP_OK) return s_imu_state;
    uint8_t chip_id = 0;
    if (i2c_read_reg(s_imu_dev, 0x00, &chip_id, 1) != ESP_OK || chip_id != 0x24) return s_imu_state;
    s_imu_state = IMU_NO_CONFIG;

    /* Load official Bosch BMI270 8192-byte config blob from /sd/bmi270.bin if user placed it. */
    if (!s_sd_mounted) return s_imu_state;
    FILE *f = fopen("/sd/bmi270.bin", "rb");
    if (!f) return s_imu_state;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz != 8192) { fclose(f); return s_imu_state; }

    (void)i2c_write_reg(s_imu_dev, 0x7C, 0x00); /* PWR_CONF: disable adv_power_save */
    esp_rom_delay_us(500);
    (void)i2c_write_reg(s_imu_dev, 0x59, 0x00); /* INIT_CTRL: start config load */

    uint8_t chunk[33];
    bool ok = true;
    for (int offset = 0; offset < 8192 && ok; offset += 32) {
        chunk[0] = 0x5E; /* INIT_DATA */
        if (fread(chunk + 1, 1, 32, f) != 32) { ok = false; break; }
        /* Set INIT_ADDR_0/1 (word offset = byte_offset / 2) */
        uint16_t word_off = (uint16_t)(offset / 2);
        ok = (i2c_write_reg(s_imu_dev, 0x5B, (uint8_t)(word_off & 0x0F)) == ESP_OK) &&
             (i2c_write_reg(s_imu_dev, 0x5C, (uint8_t)(word_off >> 4)) == ESP_OK) &&
             (i2c_master_transmit(s_imu_dev, chunk, sizeof chunk, 50) == ESP_OK);
    }
    fclose(f);
    if (!ok) return s_imu_state;
    if (i2c_write_reg(s_imu_dev, 0x59, 0x01) != ESP_OK) return s_imu_state; /* INIT_CTRL: finish */
    vTaskDelay(pdMS_TO_TICKS(25));
    uint8_t status = 0;
    if (i2c_read_reg(s_imu_dev, 0x21, &status, 1) != ESP_OK || (status & 0x01) == 0) return s_imu_state;
    /* Enable accelerometer only (PWR_CTRL = 0x04), 100 Hz normal, +/-4g */
    if (i2c_write_reg(s_imu_dev, 0x7D, 0x04) != ESP_OK) return s_imu_state;
    if (i2c_write_reg(s_imu_dev, 0x40, 0xA8) != ESP_OK) return s_imu_state;
    if (i2c_write_reg(s_imu_dev, 0x41, 0x01) != ESP_OK) return s_imu_state;
    s_imu_state = IMU_READY;
    return s_imu_state;
}

imu_state_t board_imu_state(void)
{
    return s_imu_state;
}

bool board_imu_drop_or_shake(void)
{
    if (s_imu_state != IMU_READY || !s_imu_dev) return false;
    uint8_t data[6];
    if (i2c_read_reg(s_imu_dev, 0x0C, data, sizeof data) != ESP_OK) return false;
    int16_t ax = (int16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
    int16_t ay = (int16_t)((uint16_t)data[2] | ((uint16_t)data[3] << 8));
    int16_t az = (int16_t)((uint16_t)data[4] | ((uint16_t)data[5] << 8));
    /* +/-4g scale -> 1g = 8192 LSB */
    float mag_g = sqrtf((float)ax * ax + (float)ay * ay + (float)az * az) / 8192.0f;
    return (mag_g < 0.30f || mag_g > 3.10f);
}

esp_err_t board_led_init(void)
{
    rmt_tx_channel_config_t lc = {
        .gpio_num = 21,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10000000,
        .mem_block_symbols = 48,
        .trans_queue_depth = 1,
    };
    rmt_bytes_encoder_config_t ec = {
        .bit0 = { .level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9 },
        .bit1 = { .level0 = 1, .duration0 = 8, .level1 = 0, .duration1 = 4 },
        .flags.msb_first = 1,
    };
    RETURN_ERROR(rmt_new_tx_channel(&lc, &s_led_chan));
    RETURN_ERROR(rmt_new_bytes_encoder(&ec, &s_led_enc));
    RETURN_ERROR(rmt_enable(s_led_chan));
    s_led_ok = true;
    board_led_rgb(0, 0, 0);
    return ESP_OK;
}

void board_led_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_led_ok) return;
    static uint8_t grb[3];
    grb[0] = g; grb[1] = r; grb[2] = b;
    rmt_transmit_config_t tx = {0};
    if (rmt_transmit(s_led_chan, s_led_enc, grb, sizeof grb, &tx) == ESP_OK) {
        (void)rmt_tx_wait_all_done(s_led_chan, 20);
    }
}
