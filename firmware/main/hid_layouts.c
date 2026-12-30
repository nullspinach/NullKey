#include "hid_layouts.h"

static const char *const NAMES[LAYOUT_COUNT] = { "US", "UK", "DE", "FR", "ES" };

const char *hid_layout_name(hid_layout_t layout)
{
    return ((unsigned)layout < LAYOUT_COUNT) ? NAMES[layout] : "US";
}

/* Base US QWERTY table for ASCII 0x20..0x7E */
static bool map_us(unsigned char c, hid_stroke_t *out)
{
    if (c >= 'a' && c <= 'z') { out->mod = 0; out->usage = (uint8_t)(0x04 + (c - 'a')); return true; }
    if (c >= 'A' && c <= 'Z') { out->mod = HID_MOD_LSHIFT; out->usage = (uint8_t)(0x04 + (c - 'A')); return true; }
    if (c >= '1' && c <= '9') { out->mod = 0; out->usage = (uint8_t)(0x1E + (c - '1')); return true; }
    switch (c) {
    case '0':  out->mod = 0; out->usage = 0x27; return true;
    case ' ':  out->mod = 0; out->usage = 0x2C; return true;
    case '-':  out->mod = 0; out->usage = 0x2D; return true;
    case '=':  out->mod = 0; out->usage = 0x2E; return true;
    case '[':  out->mod = 0; out->usage = 0x2F; return true;
    case ']':  out->mod = 0; out->usage = 0x30; return true;
    case '\\': out->mod = 0; out->usage = 0x31; return true;
    case ';':  out->mod = 0; out->usage = 0x33; return true;
    case '\'': out->mod = 0; out->usage = 0x34; return true;
    case '`':  out->mod = 0; out->usage = 0x35; return true;
    case ',':  out->mod = 0; out->usage = 0x36; return true;
    case '.':  out->mod = 0; out->usage = 0x37; return true;
    case '/':  out->mod = 0; out->usage = 0x38; return true;

    case '!':  out->mod = HID_MOD_LSHIFT; out->usage = 0x1E; return true;
    case '@':  out->mod = HID_MOD_LSHIFT; out->usage = 0x1F; return true;
    case '#':  out->mod = HID_MOD_LSHIFT; out->usage = 0x20; return true;
    case '$':  out->mod = HID_MOD_LSHIFT; out->usage = 0x21; return true;
    case '%':  out->mod = HID_MOD_LSHIFT; out->usage = 0x22; return true;
    case '^':  out->mod = HID_MOD_LSHIFT; out->usage = 0x23; return true;
    case '&':  out->mod = HID_MOD_LSHIFT; out->usage = 0x24; return true;
    case '*':  out->mod = HID_MOD_LSHIFT; out->usage = 0x25; return true;
    case '(':  out->mod = HID_MOD_LSHIFT; out->usage = 0x26; return true;
    case ')':  out->mod = HID_MOD_LSHIFT; out->usage = 0x27; return true;
    case '_':  out->mod = HID_MOD_LSHIFT; out->usage = 0x2D; return true;
    case '+':  out->mod = HID_MOD_LSHIFT; out->usage = 0x2E; return true;
    case '{':  out->mod = HID_MOD_LSHIFT; out->usage = 0x2F; return true;
    case '}':  out->mod = HID_MOD_LSHIFT; out->usage = 0x30; return true;
    case '|':  out->mod = HID_MOD_LSHIFT; out->usage = 0x31; return true;
    case ':':  out->mod = HID_MOD_LSHIFT; out->usage = 0x33; return true;
    case '"':  out->mod = HID_MOD_LSHIFT; out->usage = 0x34; return true;
    case '~':  out->mod = HID_MOD_LSHIFT; out->usage = 0x35; return true;
    case '<':  out->mod = HID_MOD_LSHIFT; out->usage = 0x36; return true;
    case '>':  out->mod = HID_MOD_LSHIFT; out->usage = 0x37; return true;
    case '?':  out->mod = HID_MOD_LSHIFT; out->usage = 0x38; return true;
    default: return false;
    }
}

bool hid_layout_map(hid_layout_t layout, char ch, hid_stroke_t *out)
{
    if (!out) return false;
    if (ch == '\n' || ch == '\r') { out->mod = 0; out->usage = NK_HID_KEY_ENTER; return true; }
    if (ch == '\t') { out->mod = 0; out->usage = NK_HID_KEY_TAB; return true; }
    unsigned char c = (unsigned char)ch;
    if (c < 0x20 || c > 0x7E) return false;

    if (layout == LAYOUT_US) return map_us(c, out);

    if (layout == LAYOUT_UK) {
        switch (c) {
        case '"':  out->mod = HID_MOD_LSHIFT; out->usage = 0x1F; return true; /* Shift+2 */
        case '@':  out->mod = HID_MOD_LSHIFT; out->usage = 0x34; return true; /* Shift+' */
        case '#':  out->mod = 0; out->usage = 0x32; return true;              /* ISO Non-US # */
        case '~':  out->mod = HID_MOD_LSHIFT; out->usage = 0x32; return true;
        case '\\': out->mod = 0; out->usage = 0x64; return true;              /* ISO Non-US \ */
        case '|':  out->mod = HID_MOD_LSHIFT; out->usage = 0x64; return true;
        default:   return map_us(c, out);
        }
    }

    if (layout == LAYOUT_DE) {
        /* QWERTZ swap: Y <-> Z */
        if (c == 'y') { out->mod = 0; out->usage = 0x1D; return true; }
        if (c == 'Y') { out->mod = HID_MOD_LSHIFT; out->usage = 0x1D; return true; }
        if (c == 'z') { out->mod = 0; out->usage = 0x1C; return true; }
        if (c == 'Z') { out->mod = HID_MOD_LSHIFT; out->usage = 0x1C; return true; }
        switch (c) {
        case '"':  out->mod = HID_MOD_LSHIFT; out->usage = 0x1F; return true;
        case '&':  out->mod = HID_MOD_LSHIFT; out->usage = 0x23; return true;
        case '/':  out->mod = HID_MOD_LSHIFT; out->usage = 0x24; return true;
        case '(':  out->mod = HID_MOD_LSHIFT; out->usage = 0x25; return true;
        case ')':  out->mod = HID_MOD_LSHIFT; out->usage = 0x26; return true;
        case '=':  out->mod = HID_MOD_LSHIFT; out->usage = 0x27; return true;
        case '?':  out->mod = HID_MOD_LSHIFT; out->usage = 0x2D; return true;
        case '+':  out->mod = 0; out->usage = 0x30; return true;
        case '*':  out->mod = HID_MOD_LSHIFT; out->usage = 0x30; return true;
        case '#':  out->mod = 0; out->usage = 0x32; return true;
        case '\'': out->mod = HID_MOD_LSHIFT; out->usage = 0x32; return true;
        case '-':  out->mod = 0; out->usage = 0x38; return true;
        case '_':  out->mod = HID_MOD_LSHIFT; out->usage = 0x38; return true;
        case ';':  out->mod = HID_MOD_LSHIFT; out->usage = 0x36; return true;
        case ':':  out->mod = HID_MOD_LSHIFT; out->usage = 0x37; return true;
        case '<':  out->mod = 0; out->usage = 0x64; return true;
        case '>':  out->mod = HID_MOD_LSHIFT; out->usage = 0x64; return true;
        case '|':  out->mod = HID_MOD_RALT; out->usage = 0x64; return true;
        case '@':  out->mod = HID_MOD_RALT; out->usage = 0x14; return true; /* AltGr+Q */
        case '{':  out->mod = HID_MOD_RALT; out->usage = 0x24; return true; /* AltGr+7 */
        case '[':  out->mod = HID_MOD_RALT; out->usage = 0x25; return true; /* AltGr+8 */
        case ']':  out->mod = HID_MOD_RALT; out->usage = 0x26; return true; /* AltGr+9 */
        case '}':  out->mod = HID_MOD_RALT; out->usage = 0x27; return true; /* AltGr+0 */
        case '\\': out->mod = HID_MOD_RALT; out->usage = 0x2D; return true;
        case '~':  out->mod = HID_MOD_RALT; out->usage = 0x30; return true;
        case '^':  return false; /* dead key on DE */
        case '`':  return false; /* dead key on DE */
        default:   return map_us(c, out);
        }
    }

    if (layout == LAYOUT_FR) {
        /* AZERTY swaps: A<->Q, Z<->W, M at ';' */
        if (c == 'a') { out->mod = 0; out->usage = 0x14; return true; }
        if (c == 'A') { out->mod = HID_MOD_LSHIFT; out->usage = 0x14; return true; }
        if (c == 'q') { out->mod = 0; out->usage = 0x04; return true; }
        if (c == 'Q') { out->mod = HID_MOD_LSHIFT; out->usage = 0x04; return true; }
        if (c == 'z') { out->mod = 0; out->usage = 0x1A; return true; }
        if (c == 'Z') { out->mod = HID_MOD_LSHIFT; out->usage = 0x1A; return true; }
        if (c == 'w') { out->mod = 0; out->usage = 0x1D; return true; }
        if (c == 'W') { out->mod = HID_MOD_LSHIFT; out->usage = 0x1D; return true; }
        if (c == 'm') { out->mod = 0; out->usage = 0x33; return true; }
        if (c == 'M') { out->mod = HID_MOD_LSHIFT; out->usage = 0x33; return true; }
        /* Digits on AZERTY require Shift */
        if (c >= '1' && c <= '9') { out->mod = HID_MOD_LSHIFT; out->usage = (uint8_t)(0x1E + (c - '1')); return true; }
        switch (c) {
        case '0':  out->mod = HID_MOD_LSHIFT; out->usage = 0x27; return true;
        case '&':  out->mod = 0; out->usage = 0x1E; return true;
        case '"':  out->mod = 0; out->usage = 0x20; return true;
        case '\'': out->mod = 0; out->usage = 0x21; return true;
        case '(':  out->mod = 0; out->usage = 0x22; return true;
        case '-':  out->mod = 0; out->usage = 0x23; return true;
        case '_':  out->mod = 0; out->usage = 0x25; return true;
        case ')':  out->mod = 0; out->usage = 0x2D; return true;
        case '=':  out->mod = 0; out->usage = 0x2E; return true;
        case '+':  out->mod = HID_MOD_LSHIFT; out->usage = 0x2E; return true;
        case '$':  out->mod = 0; out->usage = 0x30; return true;
        case '*':  out->mod = 0; out->usage = 0x32; return true;
        case ',':  out->mod = 0; out->usage = 0x10; return true; /* M key position */
        case '?':  out->mod = HID_MOD_LSHIFT; out->usage = 0x10; return true;
        case ';':  out->mod = 0; out->usage = 0x36; return true;
        case '.':  out->mod = HID_MOD_LSHIFT; out->usage = 0x36; return true;
        case ':':  out->mod = 0; out->usage = 0x37; return true;
        case '/':  out->mod = HID_MOD_LSHIFT; out->usage = 0x37; return true;
        case '!':  out->mod = 0; out->usage = 0x38; return true;
        case '<':  out->mod = 0; out->usage = 0x64; return true;
        case '>':  out->mod = HID_MOD_LSHIFT; out->usage = 0x64; return true;
        case '#':  out->mod = HID_MOD_RALT; out->usage = 0x20; return true;
        case '{':  out->mod = HID_MOD_RALT; out->usage = 0x21; return true;
        case '[':  out->mod = HID_MOD_RALT; out->usage = 0x22; return true;
        case '|':  out->mod = HID_MOD_RALT; out->usage = 0x23; return true;
        case '\\': out->mod = HID_MOD_RALT; out->usage = 0x25; return true;
        case '@':  out->mod = HID_MOD_RALT; out->usage = 0x27; return true;
        case ']':  out->mod = HID_MOD_RALT; out->usage = 0x2D; return true;
        case '}':  out->mod = HID_MOD_RALT; out->usage = 0x2E; return true;
        case '%':  out->mod = HID_MOD_LSHIFT; out->usage = 0x34; return true;
        case '^':  return false; /* dead key */
        case '`':  return false; /* dead key */
        case '~':  return false; /* dead key */
        default:   return map_us(c, out);
        }
    }

    if (layout == LAYOUT_ES) {
        switch (c) {
        case '"':  out->mod = HID_MOD_LSHIFT; out->usage = 0x1F; return true;
        case '&':  out->mod = HID_MOD_LSHIFT; out->usage = 0x23; return true;
        case '/':  out->mod = HID_MOD_LSHIFT; out->usage = 0x24; return true;
        case '(':  out->mod = HID_MOD_LSHIFT; out->usage = 0x25; return true;
        case ')':  out->mod = HID_MOD_LSHIFT; out->usage = 0x26; return true;
        case '=':  out->mod = HID_MOD_LSHIFT; out->usage = 0x27; return true;
        case '\'': out->mod = 0; out->usage = 0x2D; return true;
        case '?':  out->mod = HID_MOD_LSHIFT; out->usage = 0x2D; return true;
        case '+':  out->mod = 0; out->usage = 0x30; return true;
        case '*':  out->mod = HID_MOD_LSHIFT; out->usage = 0x30; return true;
        case '-':  out->mod = 0; out->usage = 0x38; return true;
        case '_':  out->mod = HID_MOD_LSHIFT; out->usage = 0x38; return true;
        case ';':  out->mod = HID_MOD_LSHIFT; out->usage = 0x36; return true;
        case ':':  out->mod = HID_MOD_LSHIFT; out->usage = 0x37; return true;
        case '<':  out->mod = 0; out->usage = 0x64; return true;
        case '>':  out->mod = HID_MOD_LSHIFT; out->usage = 0x64; return true;
        case '|':  out->mod = HID_MOD_RALT; out->usage = 0x1E; return true;
        case '@':  out->mod = HID_MOD_RALT; out->usage = 0x1F; return true;
        case '#':  out->mod = HID_MOD_RALT; out->usage = 0x20; return true;
        case '[':  out->mod = HID_MOD_RALT; out->usage = 0x2F; return true;
        case ']':  out->mod = HID_MOD_RALT; out->usage = 0x30; return true;
        case '{':  out->mod = HID_MOD_RALT; out->usage = 0x34; return true;
        case '}':  out->mod = HID_MOD_RALT; out->usage = 0x32; return true;
        case '\\': out->mod = HID_MOD_RALT; out->usage = 0x35; return true;
        case '^':  return false; /* dead key */
        case '`':  return false; /* dead key */
        case '~':  return false; /* dead key */
        default:   return map_us(c, out);
        }
    }
    return false;
}

bool hid_layout_validate(hid_layout_t layout, const char *str, char *bad_ch)
{
    if (!str) return false;
    hid_stroke_t dummy;
    for (size_t i = 0; str[i] != '\0'; ++i) {
        if (!hid_layout_map(layout, str[i], &dummy)) {
            if (bad_ch) *bad_ch = str[i];
            return false;
        }
    }
    return true;
}
