#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Auto-probe external I2C RTC (DS3231 at 0x68 or BM8563 at 0x51) on I2C_NUM_1 */
bool clock_rtc_probe_and_load(uint64_t *out_utc);
bool clock_rtc_save(uint64_t utc_epoch);

/* Parse "YYYY-MM-DD HH:MM" UTC string strictly */
bool clock_parse_manual_utc(const char *str, uint64_t *out_utc);

/* Parse BLE Current Time Service (0x2A2B + 0x2A0F) strictly into UTC epoch */
bool clock_parse_cts_utc(const uint8_t *ct, size_t ct_len,
                         const uint8_t *lti, size_t lti_len,
                         uint64_t *out_utc);

/* Format epoch to "YYYY-MM-DD HH:MM" */
void clock_format_utc(uint64_t utc_epoch, char *out, size_t out_cap);
