#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    TOTP_ALG_SHA1 = 0,
    TOTP_ALG_SHA256 = 1,
    TOTP_ALG_SHA512 = 2,
} totp_alg_t;

/* Decode RFC 4648 Base32 (case-insensitive, ignores spaces, hyphens, '=').
 * Returns decoded byte count on success, or negative index on invalid char. */
int totp_base32_decode(const char *src, uint8_t *out, size_t out_cap);

/* Compute RFC 6238 TOTP code. Writes null-terminated digits to out_code
 * (must be at least digits + 1 bytes). Optionally writes seconds left in window. */
bool totp_generate(const char *base32_secret,
                   uint64_t unix_utc,
                   totp_alg_t alg,
                   uint8_t digits,
                   uint8_t period_sec,
                   char *out_code,
                   size_t out_cap,
                   uint8_t *out_remaining);

/* Format 6-digit "482910" -> "482 910", or 8-digit "12345678" -> "1234 5678". */
void totp_format_spaced(const char *code, char *out, size_t out_cap);
