#include "clock_sync.h"
#ifndef HOST
#include "board.h"
#endif

#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#ifndef HOST
#include "driver/i2c_master.h"

static uint8_t bcd2bin(uint8_t v) { return (uint8_t)(((v >> 4) * 10) + (v & 0x0F)); }
static uint8_t bin2bcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

static i2c_master_dev_handle_t s_rtc_dev;
static uint8_t s_rtc_addr; /* 0x68 DS3231, 0x51 BM8563 */
#endif

static uint64_t tm_to_utc(int year, int mon, int day, int hour, int min, int sec)
{
    /* Howard Hinnant days-from-civil algorithm (pure UTC, no TZ side effects!) */
    int y = year - (mon <= 2 ? 1 : 0);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (unsigned)((153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + day - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = (int64_t)era * 146097 + (int64_t)doe - 719468;
    if (days < 0) return 0;
    return (uint64_t)days * 86400ULL + (uint64_t)hour * 3600ULL + (uint64_t)min * 60ULL + (uint64_t)sec;
}

static bool is_valid_date(int yr, int mon, int day, int hr, int min, int sec)
{
    if (yr < 2026 || yr > 2099 || mon < 1 || mon > 12 || hr < 0 || hr > 23 || min < 0 || min > 59 || sec < 0 || sec > 59) {
        return false;
    }
    static const int MDAYS[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    int leap = ((yr % 4 == 0) && (yr % 100 != 0 || yr % 400 == 0)) ? 1 : 0;
    int maxd = MDAYS[mon - 1] + (mon == 2 ? leap : 0);
    return day >= 1 && day <= maxd;
}

#ifndef HOST
bool clock_rtc_probe_and_load(uint64_t *out_utc)
{
    i2c_master_bus_handle_t bus = (i2c_master_bus_handle_t)board_i2c_bus();
    if (!bus || !out_utc) return false;
    uint8_t reg = 0;
    uint8_t raw[7] = {0};

    if (i2c_master_probe(bus, 0x68, 25) == ESP_OK) {
        if (s_rtc_dev && s_rtc_addr != 0x68) {
            (void)i2c_master_bus_rm_device(s_rtc_dev);
            s_rtc_dev = NULL; s_rtc_addr = 0;
        }
        if (!s_rtc_dev) {
            const i2c_device_config_t cfg = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x68, .scl_speed_hz = 100000 };
            if (i2c_master_bus_add_device(bus, &cfg, &s_rtc_dev) == ESP_OK) s_rtc_addr = 0x68;
        }
        if (s_rtc_dev && s_rtc_addr == 0x68) {
            uint8_t stat = 0, sreg = 0x0F;
            bool osf_ok = (i2c_master_transmit_receive(s_rtc_dev, &sreg, 1, &stat, 1, 25) == ESP_OK) && ((stat & 0x80) == 0);
            reg = 0x00;
            if (osf_ok && i2c_master_transmit_receive(s_rtc_dev, &reg, 1, raw, 7, 30) == ESP_OK) {
                int sec = bcd2bin(raw[0] & 0x7F);
                int min = bcd2bin(raw[1] & 0x7F);
                int hr  = bcd2bin(raw[2] & 0x3F);
                int day = bcd2bin(raw[4] & 0x3F);
                int mon = bcd2bin(raw[5] & 0x1F);
                int yr  = 2000 + bcd2bin(raw[6]);
                if (is_valid_date(yr, mon, day, hr, min, sec)) {
                    *out_utc = tm_to_utc(yr, mon, day, hr, min, sec);
                    struct timeval tv = { .tv_sec = (time_t)*out_utc, .tv_usec = 0 };
                    settimeofday(&tv, NULL);
                    return true;
                }
            }
        }
    }
    if (i2c_master_probe(bus, 0x51, 25) == ESP_OK) {
        if (s_rtc_dev && s_rtc_addr != 0x51) {
            (void)i2c_master_bus_rm_device(s_rtc_dev);
            s_rtc_dev = NULL; s_rtc_addr = 0;
        }
        if (!s_rtc_dev) {
            const i2c_device_config_t cfg = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x51, .scl_speed_hz = 100000 };
            if (i2c_master_bus_add_device(bus, &cfg, &s_rtc_dev) == ESP_OK) s_rtc_addr = 0x51;
        }
        if (s_rtc_dev && s_rtc_addr == 0x51) {
            reg = 0x02;
            if (i2c_master_transmit_receive(s_rtc_dev, &reg, 1, raw, 7, 30) == ESP_OK && (raw[0] & 0x80) == 0) {
                int sec = bcd2bin(raw[0] & 0x7F);
                int min = bcd2bin(raw[1] & 0x7F);
                int hr  = bcd2bin(raw[2] & 0x3F);
                int day = bcd2bin(raw[3] & 0x3F);
                int mon = bcd2bin(raw[5] & 0x1F);
                int yr  = 2000 + bcd2bin(raw[6]);
                if (is_valid_date(yr, mon, day, hr, min, sec)) {
                    *out_utc = tm_to_utc(yr, mon, day, hr, min, sec);
                    struct timeval tv = { .tv_sec = (time_t)*out_utc, .tv_usec = 0 };
                    settimeofday(&tv, NULL);
                    return true;
                }
            }
        }
    }
    return false;
}

bool clock_rtc_save(uint64_t utc_epoch)
{
    if (!s_rtc_dev || !s_rtc_addr) return false;
    time_t t = (time_t)utc_epoch;
    struct tm g;
    gmtime_r(&t, &g);
    uint8_t yr = (uint8_t)((g.tm_year + 1900) - 2000);
    if (s_rtc_addr == 0x68) {
        uint8_t buf[8] = {
            0x00, bin2bcd((uint8_t)g.tm_sec), bin2bcd((uint8_t)g.tm_min),
            bin2bcd((uint8_t)g.tm_hour), bin2bcd((uint8_t)(g.tm_wday + 1)),
            bin2bcd((uint8_t)g.tm_mday), bin2bcd((uint8_t)(g.tm_mon + 1)), bin2bcd(yr),
        };
        return i2c_master_transmit(s_rtc_dev, buf, sizeof buf, 30) == ESP_OK;
    }
    if (s_rtc_addr == 0x51) {
        uint8_t buf[8] = {
            0x02, bin2bcd((uint8_t)g.tm_sec), bin2bcd((uint8_t)g.tm_min),
            bin2bcd((uint8_t)g.tm_hour), bin2bcd((uint8_t)g.tm_mday),
            bin2bcd((uint8_t)g.tm_wday), bin2bcd((uint8_t)(g.tm_mon + 1)), bin2bcd(yr),
        };
        return i2c_master_transmit(s_rtc_dev, buf, sizeof buf, 30) == ESP_OK;
    }
    return false;
}
#endif

bool clock_parse_cts_utc(const uint8_t *ct, size_t ct_len,
                         const uint8_t *lti, size_t lti_len,
                         uint64_t *out_utc)
{
    if (!ct || ct_len < 7 || !lti || lti_len < 2 || !out_utc) return false;
    int yr  = (int)((uint16_t)ct[0] | ((uint16_t)ct[1] << 8));
    int mon = (int)ct[2];
    int day = (int)ct[3];
    int hr  = (int)ct[4];
    int min = (int)ct[5];
    int sec = (int)ct[6];
    if (!is_valid_date(yr, mon, day, hr, min, sec)) return false;

    int8_t tz_q = (int8_t)lti[0];
    uint8_t dst_q = lti[1];
    /* Guard Bluetooth SIG "unknown" sentinels (-128 TZ, 255 DST) so we never shift TOTP by local offset */
    if (tz_q < -48 || tz_q > 56) return false;
    if (dst_q != 0 && dst_q != 2 && dst_q != 4 && dst_q != 8) return false;

    uint64_t local_epoch = tm_to_utc(yr, mon, day, hr, min, sec);
    int64_t offset_sec = ((int64_t)tz_q + (int64_t)dst_q) * 900LL;
    int64_t utc = (int64_t)local_epoch - offset_sec;
    if (utc < 1767225600LL || utc >= 4102444800LL) return false;
    *out_utc = (uint64_t)utc;
    return true;
}

bool clock_parse_manual_utc(const char *str, uint64_t *out_utc)
{
    if (!str || !out_utc) return false;
    int yr = 0, mo = 0, dy = 0, hh = 0, mm = 0;
    if (sscanf(str, "%d-%d-%d %d:%d", &yr, &mo, &dy, &hh, &mm) != 5) return false;
    if (!is_valid_date(yr, mo, dy, hh, mm, 0)) return false;
    *out_utc = tm_to_utc(yr, mo, dy, hh, mm, 0);
    return true;
}

void clock_format_utc(uint64_t utc_epoch, char *out, size_t out_cap)
{
    if (!out || out_cap < 17) return;
    time_t t = (time_t)utc_epoch;
    struct tm g;
#ifdef _WIN32
    gmtime_s(&g, &t);
#else
    gmtime_r(&t, &g);
#endif
    snprintf(out, out_cap, "%04d-%02d-%02d %02d:%02d",
             g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min);
}
