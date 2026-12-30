#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    LAYOUT_US = 0,
    LAYOUT_UK = 1,
    LAYOUT_DE = 2,
    LAYOUT_FR = 3,
    LAYOUT_ES = 4,
    LAYOUT_COUNT = 5,
} hid_layout_t;

#define HID_MOD_LCTRL  (1u << 0)
#define HID_MOD_LSHIFT (1u << 1)
#define HID_MOD_LALT   (1u << 2)
#define HID_MOD_RALT   (1u << 6) /* AltGr for DE/FR/ES/UK */

#define NK_HID_KEY_ENTER  0x28u
#define NK_HID_KEY_TAB    0x2Bu

typedef struct {
    uint8_t mod;
    uint8_t usage;
} hid_stroke_t;

const char *hid_layout_name(hid_layout_t layout);

/* Map printable ASCII 0x20..0x7E (+ '\t', '\n') to HID (modifier, usage).
 * Returns false if character cannot be represented safely in target layout. */
bool hid_layout_map(hid_layout_t layout, char ch, hid_stroke_t *out);

/* Pre-validate entire string before typing a single character.
 * If false, writes first offending character into *bad_ch (if non-NULL). */
bool hid_layout_validate(hid_layout_t layout, const char *str, char *bad_ch);
