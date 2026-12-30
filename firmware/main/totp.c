#include "totp.h"
#include "crypto_vault.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "mbedtls/md.h"

static int b32_val(unsigned char ch)
{
    ch = (unsigned char)toupper(ch);
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= '2' && ch <= '7') return 26 + (ch - '2');
    return -1;
}

int totp_base32_decode(const char *src, uint8_t *out, size_t out_cap)
{
    if (!src || !out || out_cap == 0) return -1;
    uint32_t acc = 0;
    int bits = 0;
    size_t written = 0;
    for (int i = 0; src[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == ' ' || c == '-' || c == '\t' || c == '=') continue;
        int v = b32_val(c);
        if (v < 0) return -(i + 1);
        acc = (acc << 5) | (uint32_t)v;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            if (written >= out_cap) return -255;
            out[written++] = (uint8_t)((acc >> bits) & 0xFFu);
        }
    }
    return written > 0 ? (int)written : -1;
}

bool totp_generate(const char *base32_secret,
                   uint64_t unix_utc,
                   totp_alg_t alg,
                   uint8_t digits,
                   uint8_t period_sec,
                   char *out_code,
                   size_t out_cap,
                   uint8_t *out_remaining)
{
    if (!base32_secret || !out_code) return false;
    if (digits != 6 && digits != 8) return false;
    if (period_sec != 30 && period_sec != 60) return false;
    if (out_cap < (size_t)digits + 1) return false;

    uint8_t key[64];
    int key_len = totp_base32_decode(base32_secret, key, sizeof key);
    if (key_len <= 0) {
        ns_memzero(key, sizeof key);
        return false;
    }

    uint64_t counter = unix_utc / (uint64_t)period_sec;
    uint8_t rem = (uint8_t)(period_sec - (unix_utc % (uint64_t)period_sec));
    if (out_remaining) *out_remaining = rem;

    uint8_t msg[8];
    for (int i = 7; i >= 0; --i) {
        msg[i] = (uint8_t)(counter & 0xFFu);
        counter >>= 8;
    }

    mbedtls_md_type_t md_type = MBEDTLS_MD_SHA1;
    size_t digest_len = 20;
    if (alg == TOTP_ALG_SHA1) {
        md_type = MBEDTLS_MD_SHA1;
        digest_len = 20;
    } else if (alg == TOTP_ALG_SHA256) {
        md_type = MBEDTLS_MD_SHA256;
        digest_len = 32;
    } else if (alg == TOTP_ALG_SHA512) {
        md_type = MBEDTLS_MD_SHA512;
        digest_len = 64;
    } else {
        ns_memzero(key, sizeof key);
        return false;
    }

    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(md_type);
    if (!info) {
        ns_memzero(key, sizeof key);
        return false;
    }

    uint8_t hmac[64];
    int rc = mbedtls_md_hmac(info, key, (size_t)key_len, msg, sizeof msg, hmac);
    ns_memzero(key, sizeof key);
    if (rc != 0) {
        ns_memzero(hmac, sizeof hmac);
        return false;
    }

    size_t off = hmac[digest_len - 1] & 0x0Fu;
    uint32_t bin = ((uint32_t)(hmac[off] & 0x7Fu) << 24) |
                   ((uint32_t)hmac[off + 1] << 16) |
                   ((uint32_t)hmac[off + 2] << 8) |
                   ((uint32_t)hmac[off + 3]);
    ns_memzero(hmac, sizeof hmac);

    uint32_t mod = (digits == 8) ? 100000000u : 1000000u;
    uint32_t code = bin % mod;
    if (digits == 8) snprintf(out_code, out_cap, "%08u", (unsigned)code);
    else snprintf(out_code, out_cap, "%06u", (unsigned)code);
    return true;
}

void totp_format_spaced(const char *code, char *out, size_t out_cap)
{
    if (!code || !out || out_cap == 0) return;
    size_t n = strlen(code);
    if (n == 6 && out_cap >= 8) {
        out[0] = code[0]; out[1] = code[1]; out[2] = code[2];
        out[3] = ' ';
        out[4] = code[3]; out[5] = code[4]; out[6] = code[5];
        out[7] = '\0';
    } else if (n == 8 && out_cap >= 10) {
        out[0] = code[0]; out[1] = code[1]; out[2] = code[2]; out[3] = code[3];
        out[4] = ' ';
        out[5] = code[4]; out[6] = code[5]; out[7] = code[6]; out[8] = code[7];
        out[9] = '\0';
    } else {
        strncpy(out, code, out_cap - 1);
        out[out_cap - 1] = '\0';
    }
}
