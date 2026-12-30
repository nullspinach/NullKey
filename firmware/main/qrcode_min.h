#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define QR_MAX_SIZE 37 /* Version 5: 37x37 modules, up to 106 byte-mode chars (ECC L) */

typedef struct {
    int size;                          /* 21, 25, 29, 33, or 37 */
    uint8_t modules[QR_MAX_SIZE * QR_MAX_SIZE]; /* 1 = dark, 0 = light */
} qr_code_t;

bool qr_encode_bytes(const uint8_t *data, size_t len, qr_code_t *out);
