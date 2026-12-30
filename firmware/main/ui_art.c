#include "ui_art.h"
#include "totp.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void headset(int lift, int tint);

#define RGB(r, g, b) ((uint16_t)((((r) & 248) << 8) | (((g) & 252) << 3) | ((b) >> 3)))
#define PI 3.14159265f

typedef struct {
    const char *name, *family;
    uint16_t accent, counter, mid, dim, ground, paper;
} Palette;

static const Palette PALETTES[NK_PALETTE_COUNT] = {
#include "palettes.inc"
};

static const uint8_t FONT5[128][7] = {
#include "letter.inc"
};

static const uint8_t FONT8[][8] = {
#include "font.inc"
};

static const char *const SKIN_NAMES[NK_SKIN_COUNT] = {
    "CIPHER DIAL", "TERMINAL", "BUNKER", "LEAF IMPRINT", "NIGHT WINDOW", "HIGH VOLT",
};

static const char *const LAYOUT_CODES[5] = { "US", "UK", "DE", "FR", "ES" };

const char *nk_palette_name(int id)   { return PALETTES[(unsigned)id % NK_PALETTE_COUNT].name; }
const char *nk_palette_family(int id) { return PALETTES[(unsigned)id % NK_PALETTE_COUNT].family; }
const char *nk_skin_name(int id)      { return SKIN_NAMES[(unsigned)id % NK_SKIN_COUNT]; }
const char *nk_layout_code(int id)    { return LAYOUT_CODES[(unsigned)id % 5]; }

const char *nk_clk_name(nk_clk_src_t src)
{
    switch (src) {
    case CLK_RTC:    return "RTC";
    case CLK_USB:    return "USB";
    case CLK_BLE:    return "BLE";
    case CLK_TLS:    return "TLS";
    case CLK_MANUAL: return "MAN";
    default:         return "NO CLK";
    }
}

void nk_theme_rgb(int id, uint8_t *r, uint8_t *g, uint8_t *b)
{
    uint16_t c = PALETTES[(unsigned)id % NK_PALETTE_COUNT].accent;
    if (r) *r = (uint8_t)(((c >> 11) & 31) * 255 / 31);
    if (g) *g = (uint8_t)(((c >> 5) & 63) * 255 / 63);
    if (b) *b = (uint8_t)((c & 31) * 255 / 31);
}

/* Stripe rendering context */
static const nk_ui_t *s;
static uint16_t *buf;
static int s_top, s_left = 0, s_right = SCREEN_W;
static uint16_t A, H, M, D, B, W;

static uint16_t blend565(uint16_t c1, uint16_t c2, float t)
{
    if (t <= 0) return c1;
    if (t >= 1) return c2;
    int r1 = (c1 >> 11) & 31, g1 = (c1 >> 5) & 63, b1 = c1 & 31;
    int r2 = (c2 >> 11) & 31, g2 = (c2 >> 5) & 63, b2 = c2 & 31;
    return (uint16_t)(((int)roundf(r1 + (r2 - r1) * t) << 11) |
                      ((int)roundf(g1 + (g2 - g1) * t) << 5) |
                      (int)roundf(b1 + (b2 - b1) * t));
}

static float clampf(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static float ease(float x)   { x = clampf(x); return x * x * (3 - 2 * x); }

static void use_pal(int id)
{
    const Palette *p = &PALETTES[(unsigned)id % NK_PALETTE_COUNT];
    A = p->accent; H = p->counter; M = p->mid; D = p->dim; B = p->ground; W = p->paper;
}

static void px(int x, int y, uint16_t c)
{
    if (x < s_left || x >= s_right || y < s_top || y >= s_top + STRIPE_H || y < 0 || y >= SCREEN_H) return;
    buf[(y - s_top) * SCREEN_W + x] = c;
}

static void box(int x, int y, int w, int h, uint16_t c)
{
    int x0 = x < s_left ? s_left : x;
    int x1 = x + w > s_right ? s_right : x + w;
    if (x0 >= x1) return;
    int y0 = y < s_top ? s_top : y;
    int y1 = y + h > s_top + STRIPE_H ? s_top + STRIPE_H : y + h;
    if (y0 < 0) y0 = 0;
    if (y1 > SCREEN_H) y1 = SCREEN_H;
    for (int j = y0; j < y1; ++j) {
        uint16_t *p = &buf[(j - s_top) * SCREEN_W + x0];
        for (int i = x0; i < x1; ++i) *p++ = c;
    }
}

static void box_dither(int x, int y, int w, int h, uint16_t c)
{
    int x0 = x < s_left ? s_left : x;
    int x1 = x + w > s_right ? s_right : x + w;
    int y0 = y < s_top ? s_top : y;
    int y1 = y + h > s_top + STRIPE_H ? s_top + STRIPE_H : y + h;
    for (int j = y0; j < y1; ++j)
        for (int i = x0; i < x1; ++i)
            if (((i + j) & 1) == 0) px(i, j, c);
}

static void rect_outline(int x, int y, int w, int h, uint16_t c)
{
    box(x, y, w, 1, c);
    box(x, y + h - 1, w, 1, c);
    box(x, y, 1, h, c);
    box(x + w - 1, y, 1, h, c);
}

static void brackets(int x, int y, int w, int h, int len, uint16_t c)
{
    box(x, y, len, 1, c); box(x, y, 1, len, c);
    box(x + w - len, y, len, 1, c); box(x + w - 1, y, 1, len, c);
    box(x, y + h - 1, len, 1, c); box(x, y + h - len, 1, len, c);
    box(x + w - len, y + h - 1, len, 1, c); box(x + w - 1, y + h - len, 1, len, c);
}

static void line(int x, int y, int u, int v, int z, uint16_t c)
{
    int dx = abs(u - x), dy = -abs(v - y), sx = x < u ? 1 : -1, sy = y < v ? 1 : -1, err = dx + dy;
    for (;;) {
        box(x, y, z, z, c);
        if (x == u && y == v) break;
        int e = 2 * err;
        if (e >= dy) { err += dy; x += sx; }
        if (e <= dx) { err += dx; y += sy; }
    }
}

static void disk(int cx, int cy, int r, uint16_t c)
{
    for (int j = s_top; j < s_top + STRIPE_H; ++j) {
        int dy = j - cy;
        if (abs(dy) <= r) {
            int dx = (int)sqrtf((float)(r * r - dy * dy));
            box(cx - dx, j, dx * 2 + 1, 1, c);
        }
    }
}

static void circle_arc(int cx, int cy, float r, float thick, float a0, float a1, uint16_t c)
{
    int rmax = (int)(r + thick + 1);
    int y0 = cy - rmax < s_top ? s_top : cy - rmax;
    int y1 = cy + rmax >= s_top + STRIPE_H ? s_top + STRIPE_H - 1 : cy + rmax;
    for (int j = y0; j <= y1; ++j) {
        for (int i = cx - rmax; i <= cx + rmax; ++i) {
            float dx = (float)(i - cx), dy = (float)(j - cy);
            float d = sqrtf(dx * dx + dy * dy);
            if (d < r - thick * 0.5f || d > r + thick * 0.5f) continue;
            float ang = atan2f(dy, dx);
            while (ang < a0) ang += 2 * PI;
            while (ang >= a0 + 2 * PI) ang -= 2 * PI;
            if (ang <= a1) px(i, j, c);
        }
    }
}

static void sparkle(int x, int y, int n, uint16_t c)
{
    box(x - n, y, n * 2 + 1, 1, c);
    box(x, y - n, 1, n * 2 + 1, c);
    if (n >= 4) box(x - 1, y - 1, 3, 3, c);
}

static void text5(int x, int y, const char *str, int sx, int sy, uint16_t c, int slant)
{
    if (!str) return;
    for (; *str && x < s_right; ++str, x += 6 * sx) {
        if (x + 7 * sx < s_left) continue;
        int ch = toupper((unsigned char)*str);
        if (ch < 32 || ch > 126) ch = '?';
        for (int r = 0; r < 7; ++r) {
            int off = slant ? (6 - r) * sx / 3 : 0;
            uint8_t bits = FONT5[ch][r];
            for (int k = 0; k < 5; ++k)
                if (bits & (16 >> k)) box(x + k * sx + off, y + r * sy, sx + (sx > 1 && slant), sy, c);
            if (!FONT5[ch][0] && !FONT5[ch][1] && !FONT5[ch][3] && ch != ' ' && ch != '.' && ch != '-') {
                for (int k = 0; k < 7; ++k)
                    if (FONT8[ch - 32][r] & (1 << k)) box(x + k * sx, y + r * sy, sx, sy, c);
            }
        }
    }
}

static void text8(int x, int y, const char *str, uint16_t c, int adv)
{
    if (!str) return;
    for (; *str && x < s_right; ++str, x += adv) {
        if (x + 8 < s_left) continue;
        int ch = (unsigned char)*str;
        if (ch < 32 || ch > 126) ch = '?';
        const uint8_t *g = FONT8[ch - 32];
        for (int r = 0; r < 8; ++r)
            for (int k = 0; k < 8; ++k)
                if (g[r] & (1 << k)) px(x + k, y + r, c);
    }
}

static void scroll8(int x, int y, int w, const char *str, uint16_t c, int adv)
{
    if (!str) return;
    int old_l = s_left, old_r = s_right;
    s_left = x; s_right = x + w;
    int len = (int)strlen(str) * adv;
    int off = (len > w) ? (int)((s->ms / 110) % (unsigned)(len + 24)) : 0;
    text8(x - off, y, str, c, adv);
    if (off) text8(x - off + len + 24, y, str, c, adv);
    s_left = old_l; s_right = old_r;
}

static void pill(int x, int y, const char *lbl, uint16_t bg, uint16_t fg)
{
    int w = (int)strlen(lbl) * 6 + 6;
    box(x, y, w, 11, bg);
    text5(x + 3, y + 2, lbl, 1, 1, fg, 0);
}

static void leaf_icon(int x, int y, uint16_t c)
{
    static const char *L[9] = {
        "......###","....##..#","...#...#.","..#..#.#.",".#..#..#.",
        ".#.#..#..",".##.##...",".###.....","#........"
    };
    for (int r = 0; r < 9; ++r)
        for (int k = 0; k < 9; ++k)
            if (L[r][k] == '#') px(x + k, y + r, c);
}

static void padlock_icon(int x, int y, uint16_t c, bool locked)
{
    box(x + 2, y, 3, 1, c);
    box(x + 1, y + 1, 1, locked ? 3 : 2, c);
    box(x + 5, y + 1, 1, 3, c);
    box(x, y + 4, 7, 5, c);
    px(x + 3, y + 6, B);
    px(x + 3, y + 7, B);
}

static void key_prop(int x, int y, uint16_t c, uint16_t hi)
{
    rect_outline(x, y, 5, 5, c);
    px(x + 2, y + 2, hi);
    box(x + 5, y + 2, 7, 1, c);
    box(x + 9, y + 3, 1, 2, c);
    box(x + 11, y + 3, 1, 3, hi);
}

static void buddy(buddy_pose_t pose, uint32_t ms, int x, int y, int size)
{
    headset(-1, 0); /* pure NullSpinach Buddy (no music headphones) */
    buddy_render(pose, ms, s->reduced_motion, x, y, size, s_top, buf);
}

static void cipher_dial(int cx, int cy, int r_outer, float spin, int lit_ticks, uint16_t main_c, uint16_t dim_c, uint16_t hi_c)
{
    circle_arc(cx, cy, (float)r_outer, 2.0f, spin, spin + 1.15f, main_c);
    circle_arc(cx, cy, (float)r_outer, 2.0f, spin + 1.55f, spin + 2.75f, main_c);
    circle_arc(cx, cy, (float)r_outer, 2.0f, spin + 3.15f, spin + 4.35f, main_c);
    circle_arc(cx, cy, (float)r_outer, 2.0f, spin + 4.70f, spin + 5.90f, main_c);
    circle_arc(cx, cy, (float)(r_outer - 5), 1.0f, -spin * 1.4f, -spin * 1.4f + 2.4f, dim_c);
    circle_arc(cx, cy, (float)(r_outer - 5), 1.0f, -spin * 1.4f + 3.1f, -spin * 1.4f + 5.6f, dim_c);
    for (int i = 0; i < 16; ++i) {
        float ang = i * (2 * PI / 16.0f) - PI * 0.5f;
        float r0 = (float)(r_outer + 3);
        float r1 = (float)(r_outer + (i < lit_ticks ? 6 : 4));
        line(cx + (int)roundf(cosf(ang) * r0), cy + (int)roundf(sinf(ang) * r0),
             cx + (int)roundf(cosf(ang) * r1), cy + (int)roundf(sinf(ang) * r1),
             1, (i < lit_ticks) ? hi_c : dim_c);
    }
}

static void bolt_icon(int x, int y, uint16_t c)
{
    /* High-contrast 4x7 lightning bolt (clearly visible at arm's length) */
    px(x + 2, y, c);
    px(x + 1, y + 1, c); px(x + 2, y + 1, c);
    px(x,     y + 2, c); px(x + 1, y + 2, c); px(x + 2, y + 2, c);
    px(x,     y + 3, c); px(x + 1, y + 3, c); px(x + 2, y + 3, c); px(x + 3, y + 3, c);
    px(x + 1, y + 4, c); px(x + 2, y + 4, c); px(x + 3, y + 4, c);
    px(x + 1, y + 5, c); px(x + 2, y + 5, c);
    px(x + 1, y + 6, c);
}

static void batt_badge(int x, int y, uint16_t fg)
{
    int pct = s->batt_pct >= 0 ? (s->batt_pct > 100 ? 100 : s->batt_pct) : -1;
    bool chg = (s->batt_state == BATT_CHARGING);
    bool full = (s->batt_state == BATT_FULL);
    bool pwr = (chg || full);
    uint16_t ic = pwr ? A : (pct >= 0 && pct < 15) ? H : fg;
    /* Crisp 9x6 pixel battery icon + external 4x7 bolt when charging/USB powered */
    rect_outline(x, y + 1, 8, 6, ic);
    box(x + 8, y + 3, 1, 2, ic);
    if (pct > 0 || full) {
        int show = full ? 100 : pct;
        int fw = (show * 6 + 99) / 100;
        if (fw > 6) fw = 6;
        box(x + 1, y + 2, fw, 4, pwr ? A : (pct < 15 ? H : A));
    }
    int tx = x + 11;
    if (pwr) {
        bolt_icon(x + 10, y + 1, A);
        tx = x + 16;
    }
    char bt[10];
    if (pct >= 0) snprintf(bt, sizeof bt, "%d%%%s", pct, chg ? "+" : (full ? "F" : ""));
    else strcpy(bt, "--");
    text5(tx, y + 1, bt, 1, 1, ic, 0);
}

static void topbar(const char *title, const char *right_pill, uint16_t pill_fg)
{
    box(0, 0, SCREEN_W, 17, blend565(B, D, 0.7f));
    box(0, 17, SCREEN_W, 1, D);
    leaf_icon(5, 4, A);
    text5(17, 5, title, 1, 1, A, 1);
    int right_edge = SCREEN_W - 4;
    if (right_pill && *right_pill) {
        int px0 = SCREEN_W - ((int)strlen(right_pill) * 6 + 10);
        pill(px0, 3, right_pill, D, pill_fg);
        right_edge = px0 - 3;
    }
    int pct = s->batt_pct >= 0 ? (s->batt_pct > 100 ? 100 : s->batt_pct) : -1;
    int extra = (s->batt_state != BATT_DISCHARGING) ? 11 : 0;
    int bw = ((pct == 100) ? 35 : (pct >= 10) ? 29 : 23) + extra;
    int bx = right_edge - bw;
    int title_end = 17 + (int)strlen(title) * 6 + 4;
    if (bx > title_end) batt_badge(bx, 4, W);
}

static void footer(const char *left, const char *right)
{
    box(0, 114, SCREEN_W, 1, D);
    box(0, 115, SCREEN_W, 20, blend565(B, D, 0.45f));
    if (s->notice[0]) {
        text5(6, 122, s->notice, 1, 1, A, 0);
        return;
    }
    text5(6, 122, left, 1, 1, W, 0);
    if (right && *right) text5(234 - (int)strlen(right) * 6, 122, right, 1, 1, A, 0);
}

static uint64_t adj_utc_ui(void)
{
    int64_t t = (int64_t)s->utc_epoch + (int64_t)s->clk_nudge_sec;
    return t > 0 ? (uint64_t)t : 0ULL;
}

static const char *xport_short(void)
{
    if (s->transport == XPORT_BLE) {
        return (s->ble_connected && s->ble_encrypted && s->ble_authenticated && s->ble_subscribed)
                   ? "BLE*" : "BLE";
    }
    if (s->transport == XPORT_AIRGAP) return "GAP";
    bool live = s->usb_mounted && !s->usb_suspended;
    if (s->portal_mode_boot) return live ? "NCM" : "ncm";
    if (s->usb_pure_hid) return live ? "HID" : "hid";
    return live ? "USB" : "usb";
}

/* Draws passphrase box content (supports mask, hide-length, and Fn+V peek) */
static void draw_pass_field(int x, int y, int w, int h, uint16_t border, uint16_t fg, uint16_t cur_c)
{
    box(x, y, w, h, blend565(B, D, 0.85f));
    rect_outline(x, y, w, h, border);
    text8(x + 4, y + (h - 8) / 2, ">", A, 6);
    size_t len = strlen(s->input_buf);
    if (s->peek_pass && len > 0) {
        int max_c = (w - 18) / 7;
        const char *show = (int)len > max_c ? s->input_buf + (len - (size_t)max_c) : s->input_buf;
        text8(x + 13, y + (h - 8) / 2, show, W, 7);
    } else if (s->hide_pass_len && len > 0) {
        /* Anti-shoulder-surf fixed-width animated shimmer hides exact length */
        int wave = (int)((s->ms / 180) % 10);
        for (int i = 0; i < 10; ++i) {
            box(x + 14 + i * 9, y + (h - 4) / 2, 5, 4, (i == wave) ? A : D);
        }
    } else {
        int dots = (int)(len > 11 ? 11 : len);
        for (int i = 0; i < dots; ++i) box(x + 14 + i * 9, y + (h - 5) / 2, 5, 5, fg);
        if (((s->ms / 420) & 1) == 0) box(x + 14 + dots * 9, y + 4, 2, h - 8, cur_c);
    }
}

/* =========================================================================
 * 6 SWITCHABLE LOCK SCREEN SKINS
 * ========================================================================= */

static void draw_lock_denied_overlay(void)
{
    box(0, 0, SCREEN_W, 17, blend565(B, H, 0.25f));
    box(0, 17, SCREEN_W, 1, H);
    leaf_icon(5, 4, H);
    text5(17, 5, "NULLKEY", 1, 1, H, 1);
    pill(184, 3, "DENIED", H, B);
    cipher_dial(46, 66, 34, -0.002f * (float)s->ms, 0, H, D, H);
    buddy(BUDDY_FACEPALM, s->ms, 16, 36, 60);
    box(91, 20, 1, 92, H);
    text5(100, 26, "NOPE!", 2, 2, H, 1);
    char b[32];
    snprintf(b, sizeof b, "BAD KEY / FAIL #%u", (unsigned)s->fail_count);
    text5(100, 46, b, 1, 1, W, 0);
    box(100, 62, 132, 16, blend565(B, H, 0.14f));
    rect_outline(100, 62, 132, 16, H);
    int secs = (int)((s->backoff_ms + 999) / 1000);
    uint32_t total = s->backoff_total_ms ? s->backoff_total_ms : 10000u;
    int fill = (int)((uint64_t)s->backoff_ms * 128u / total);
    if (fill > 128) fill = 128;
    box(102, 64, fill, 12, H);
    snprintf(b, sizeof b, "WAIT %02dS", secs);
    text5(106, 67, b, 1, 1, secs > 0 ? B : W, 0);
    text5(100, 88, "RAM WIPED CLEAN", 1, 1, W, 0);
    text5(100, 99, "BACKOFF ACTIVE", 1, 1, M, 0);
    footer("COOLDOWN...", "ESC BLACK");
}

static void draw_lock_verifying_overlay(void)
{
    topbar("NULLKEY", "DECRYPT", A);
    cipher_dial(46, 66, 34, 0.004f * (float)s->ms, 12, A, D, H);
    buddy(BUDDY_THINKING, s->ms, 16, 36, 60);
    box(91, 20, 1, 92, A);
    text5(100, 32, "CHECKING", 2, 1, A, 1);
    text5(100, 50, "PBKDF2-SHA256", 1, 1, W, 0);
    text5(100, 64, "AES-256-GCM AUTH", 1, 1, M, 0);
    box(100, 82, 130, 8, D);
    int bar = (int)((s->ms / 25) % 90);
    box(100 + bar, 82, 40, 8, A);
    footer("VERIFYING MASTER KEY...", "WAIT");
}

static void draw_lock_pin_overlay(void)
{
    topbar("NULLKEY / PIN", "RAM", H);
    cipher_dial(46, 66, 34, 0.0005f * (float)s->ms, (int)strlen(s->input_buf) * 2, H, D, A);
    buddy(s->input_buf[0] ? BUDDY_WORKING : BUDDY_IDLE, s->pose_ms, 16, 36, 60);
    box(91, 20, 1, 92, D);
    text5(100, 24, "QUICK PIN", 2, 1, W, 1);
    text5(100, 40, "FAST RAM RE-UNLOCK", 1, 1, H, 0);
    draw_pass_field(100, 54, 132, 20, H, W, A);
    char b[32];
    snprintf(b, sizeof b, "TRIES LEFT: %u/3", (unsigned)(s->pin_fails < 3 ? 3 - s->pin_fails : 0));
    text5(100, 82, b, 1, 1, M, 0);
    text5(100, 96, "M: FULL WIPE TO MASTER", 1, 1, A, 0);
    footer("ENTER OPEN  M WIPE", "ESC BLACK");
}

static void draw_lock_special_msg(const char *head, const char *l1, const char *l2, const char *foot_l)
{
    topbar("NULLKEY", s->sd_ok ? "SD" : "NO SD", s->sd_ok ? A : H);
    cipher_dial(46, 66, 34, 0.0005f * (float)s->ms, 0, H, D, H);
    buddy(s->vault_corrupt ? BUDDY_WARNING : BUDDY_CONFUSED, s->ms, 16, 36, 60);
    box(91, 20, 1, 92, D);
    text5(100, 28, head, 2, 1, H, 1);
    text5(100, 50, l1, 1, 1, W, 0);
    text5(100, 64, l2, 1, 1, M, 0);
    footer(foot_l, "FN+H MENU");
}

static void draw_lock_skin_cipher(void)
{
    char bat[16];
    const char *bsfx = s->batt_state == BATT_CHARGING ? "+" : (s->batt_state == BATT_FULL ? "F" : "");
    if (s->batt_pct >= 0) snprintf(bat, sizeof bat, "%d%%%s", s->batt_pct % 101, bsfx);
    else strcpy(bat, "--%");
    box(0, 0, SCREEN_W, 17, blend565(B, D, 0.7f));
    box(0, 17, SCREEN_W, 1, D);
    leaf_icon(5, 4, A);
    text5(17, 5, "NULLKEY", 1, 1, A, 1);
    text5(64, 5, "V1.0", 1, 1, M, 0);
    pill(134, 3, s->sd_ok ? "SD" : "NO", D, s->sd_ok ? A : H);
    pill(156, 3, xport_short(), D, W);
    if (s->batt_state != BATT_DISCHARGING) bolt_icon(182, 5, A);
    text5(188, 5, bat, 1, 1, s->batt_state != BATT_DISCHARGING ? A : (s->batt_pct >= 0 && s->batt_pct < 15 ? H : W), 0);
    padlock_icon(224, 4, H, true);

    for (int j = 22; j < 110; j += 8)
        for (int i = 6; i < 88; i += 8) px(i, j, D);
    int len = (int)strlen(s->input_buf);
    int lit = len > 16 ? 16 : len;
    float spin = s->reduced_motion ? 0.35f : 0.0005f * (float)s->ms;
    cipher_dial(46, 66, 34, spin, lit, A, D, H);
    buddy_pose_t p = len > 0 ? BUDDY_WORKING : s->pose;
    buddy(p, s->pose_ms, 16, 36, 60);
    box(91, 20, 1, 92, D);

    text5(100, 24, "LOCKED", 2, 2, W, 1);
    text5(100, 43, "SMALL LEAF. NO LOGS.", 1, 1, M, 0);
    draw_pass_field(100, 56, 132, 20, A, W, A);
    char info[24];
    if (s->hide_pass_len) strcpy(info, "LEN ***");
    else snprintf(info, sizeof info, "LEN %02d", len);
    text5(100, 82, info, 1, 1, H, 0);
    text5(146, 82, "NSK2 / 256-GCM", 1, 1, M, 0);
    box(100, 96, 132, 3, D);
    int bars = len * 11;
    if (bars > 132) bars = 132;
    box(100, 96, bars, 3, len >= 12 ? A : H);
    footer("ENTER OPEN  FN+V PEEK  FN+C", "FN+B BT");
}

static void draw_lock_skin_terminal(void)
{
    for (int j = 0; j < SCREEN_H; j += 2) box(0, j, SCREEN_W, 1, blend565(B, D, 0.25f));
    brackets(4, 4, 232, 127, 8, A);
    text8(12, 11, "root@nullkey:~$", M, 7);
    text8(122, 11, "unlock", A, 7);
    char b[24];
    const char *bsfx = s->batt_state == BATT_CHARGING ? "+" : (s->batt_state == BATT_FULL ? "F" : "");
    if (s->batt_pct >= 0) snprintf(b, sizeof b, "%d%%%s %s", s->batt_pct % 101, bsfx, xport_short());
    else snprintf(b, sizeof b, "--%% %s", xport_short());
    text5(180, 12, b, 1, 1, W, 0);
    box(12, 22, 216, 1, D);
    text5(14, 30, "VAULT  NSK2/64K", 1, 1, M, 0);
    text5(14, 41, "CIPHER AES-GCM", 1, 1, M, 0);
    text5(14, 52, "KDF    PBKDF2", 1, 1, M, 0);
    const char *link_lbl = s->transport == XPORT_BLE ? "RADIO  BLE SC" :
                           s->transport == XPORT_USB ? (s->portal_mode_boot ? "LINK   USB NCM" : "LINK   USB HID") :
                           "RADIO  AIR-GAP";
    text5(14, 63, link_lbl, 1, 1, A, 0);
    char ck[24];
    snprintf(ck, sizeof ck, "CLK    %s", nk_clk_name(s->clk_src));
    text5(14, 74, ck, 1, 1, W, 0);
    buddy(s->input_buf[0] ? BUDDY_WORKING : BUDDY_SNEAKY, s->pose_ms, 152, 25, 62);
    draw_pass_field(12, 84, 216, 22, A, W, A);
    text5(14, 113, s->notice[0] ? s->notice : "ENTER OPEN  ESC OFF  FN+C", 1, 1, M, 0);
    text5(200, 113, "NS/02", 1, 1, M, 0);
}

static void draw_lock_skin_bunker(void)
{
    box(0, 0, SCREEN_W, 17, D);
    for (int i = -16; i < SCREEN_W; i += 14) line(i, 0, i + 10, 16, 2, blend565(D, A, 0.35f));
    pill(6, 3, "SEALED", A, B);
    text5(56, 5, "NULLKEY BUNKER", 1, 1, W, 1);
    char b[16];
    if (s->batt_pct >= 0) snprintf(b, sizeof b, "%s %d%%", s->sd_ok ? "SD" : "NO", s->batt_pct);
    else snprintf(b, sizeof b, "%s --%%", s->sd_ok ? "SD" : "NO");
    text5(192, 5, b, 1, 1, H, 0);
    disk(120, 62, 42, D);
    circle_arc(120, 62, 42, 3.0f, 0, 2 * PI, M);
    circle_arc(120, 62, 36, 2.0f, 0.2f, 6.1f, A);
    box(66, 58, 16, 8, M); box(158, 58, 16, 8, M); box(116, 18, 8, 9, M);
    text5(8, 34, "NSK2", 1, 1, H, 0); text5(8, 44, "256G", 1, 1, M, 0);
    text5(8, 76, "ZERO", 1, 1, M, 0); text5(8, 86, "LOGS", 1, 1, A, 0);
    text5(194, 34, xport_short(), 1, 1, W, 0); text5(194, 44, nk_layout_code(s->layout), 1, 1, H, 0);
    text5(194, 76, "WAIT", 1, 1, M, 0); text5(194, 86, "KEY", 1, 1, A, 0);
    buddy(s->input_buf[0] ? BUDDY_DETERMINED : s->pose, s->pose_ms, 90, 32, 60);
    box(0, 104, SCREEN_W, 31, blend565(B, D, 0.65f));
    box(0, 104, SCREEN_W, 2, A);
    draw_pass_field(14, 110, 212, 18, H, W, A);
}

static void draw_lock_skin_imprint(void)
{
    for (int i = 132; i < SCREEN_W; i += 12) box(i, 0, 1, SCREEN_H, blend565(B, D, 0.7f));
    for (int j = 0; j < SCREEN_H; j += 12) box(132, j, 108, 1, blend565(B, D, 0.7f));
    box(132, 0, 1, SCREEN_H, M);
    int scan_y = s->reduced_motion ? 59 : 22 + (int)((s->ms / 35) % 76);
    for (int j = 20; j < 100; j += 3) {
        float u = (float)(j - 20) / 80.0f;
        int hw = (int)(sinf(u * PI) * (32.0f - 10.0f * (1.0f - u)));
        int cx = 186 + (int)((0.5f - u) * 18.0f);
        if (hw > 2) {
            box(cx - hw, j, hw * 2, 1, abs(j - scan_y) <= 2 ? H : blend565(D, A, 0.6f));
            box(cx - 1, j, 2, 3, A);
        }
    }
    line(195, 20, 173, 106, 2, A);
    box(136, scan_y, 98, 2, H);
    brackets(140, 12, 92, 98, 7, M);
    text5(142, 118, "4E 53 4B 32", 1, 1, A, 0);
    text5(8, 10, "OFFLINE KEYRING", 1, 1, M, 0);
    text5(8, 26, "NULLKEY", 2, 2, W, 1);
    box(8, 44, 114, 1, D);
    text5(8, 52, "PASS KEY", 1, 1, A, 0);
    draw_pass_field(8, 63, 114, 19, A, W, A);
    pill(8, 92, s->sd_ok ? "SD" : "NO", D, s->sd_ok ? A : H);
    pill(30, 92, xport_short(), D, W);
    batt_badge(62, 94, W);
    text5(8, 118, "ENTER OPEN", 1, 1, A, 0);
    buddy(s->input_buf[0] ? BUDDY_WORKING : BUDDY_WINK, s->pose_ms, 104, 12, 48);
}

static void draw_lock_skin_window(void)
{
    box(14, 10, 146, 86, blend565(B, D, 0.65f));
    disk(40, 30, 12, W);
    disk(46, 26, 10, blend565(B, D, 0.65f));
    for (int i = 0; i < 22; ++i) {
        int rx = 20 + (i * 29) % 134;
        int ry = 14 + ((i * 19 + (s->reduced_motion ? 0 : (int)(s->ms / 24))) % 72);
        line(rx, ry, rx - 3, ry + 7, 1, M);
    }
    box(84, 10, 4, 86, B); box(14, 52, 146, 3, B);
    rect_outline(14, 10, 146, 86, D);
    box(8, 94, 224, 5, M);
    for (int j = 52; j < 94; ++j) {
        int sp = (j - 52) / 3;
        box_dither(184 - sp, j, 32 + sp * 2, 1, blend565(B, RGB(255, 198, 104), 0.24f));
    }
    box(198, 52, 4, 40, M); box(187, 91, 26, 3, M);
    for (int j = 33; j < 52; ++j) {
        int g = (j - 33) / 3;
        box(188 - g, j, 24 + g * 2, 1, (j < 36 || j > 48) ? RGB(255, 218, 134) : RGB(242, 174, 84));
    }
    box(183, 50, 34, 2, RGB(255, 236, 170));
    buddy(s->input_buf[0] ? BUDDY_CURIOUS : BUDDY_SLEEPING, s->pose_ms, 108, 37, 62);
    pill(18, 15, "LOCKED", B, A);
    box(0, 99, SCREEN_W, 36, blend565(B, RGB(0, 0, 0), 0.4f));
    text5(10, 107, "NULLKEY", 2, 1, W, 1);
    draw_pass_field(106, 104, 124, 16, A, A, H);
    text5(10, 124, "SMALL LEAF. NO LOGS.", 1, 1, M, 0);
    text5(162, 124, xport_short(), 1, 1, H, 0);
    batt_badge(194, 123, W);
}

static void draw_lock_skin_voltage(void)
{
    uint16_t volt = A, ink = B;
    for (int j = s_top; j < s_top + STRIPE_H; ++j) {
        int cut = 158 - (j * 28) / SCREEN_H;
        box(0, j, cut, 1, volt);
        if (((j / 6) & 1) == 0) box(cut, j, 5, 1, volt);
    }
    pill(7, 8, "NULLKEY / LOCKED", ink, volt);
    text5(7, 29, "KEY", 3, 2, ink, 1);
    text5(7, 48, "PLS", 3, 2, ink, 1);
    draw_pass_field(7, 74, 126, 20, ink, volt, H);
    text5(7, 100, "NSK2 // 256-GCM", 1, 1, ink, 0);
    text5(7, 118, "ENTER OPEN   ESC OFF", 1, 1, ink, 0);
    buddy(s->input_buf[0] ? BUDDY_DETERMINED : BUDDY_EXCITED, s->pose_ms, 150, 32, 76);
    text5(168, 12, s->sd_ok ? "SD  OK" : "NO  SD", 1, 1, volt, 0);
    batt_badge(168, 23, W);
    text5(166, 118, xport_short(), 1, 1, W, 0);
}

/* =========================================================================
 * BOOT ANIMATION ("KEY-TURN" 0..2200ms)
 * ========================================================================= */

static void draw_boot(void)
{
    float t = (float)s->boot_ms;
    if (s->reduced_motion) {
        draw_lock_skin_cipher();
        return;
    }
    if (t < 380.0f) {
        float p = ease(t / 340.0f);
        int w = (int)roundf(p * 116.0f);
        box(120 - w, 67, w * 2, 1, A);
        for (int i = -6; i <= 6; ++i) {
            int tx = 120 + i * 16;
            if (abs(tx - 120) <= w) box(tx, 64, 1, 7, (i == 0) ? H : W);
        }
    }
    float glide = ease(clampf((t - 1020.0f) / 480.0f));
    float cx = 120.0f + (46.0f - 120.0f) * glide;
    float cy = 67.0f + (66.0f - 67.0f) * glide;
    float punch = (t > 730.0f && t < 1100.0f) ? sinf(clampf((t - 730.0f) / 370.0f) * PI) : 0.0f;
    if (t >= 310.0f) {
        float appear = ease(clampf((t - 310.0f) / 360.0f));
        float r = 46.0f * appear + 7.0f * punch - 12.0f * glide;
        float spin = (t < 760.0f) ? (760.0f - t) * 0.008f : 0.35f * glide;
        int lit = (t < 1500.0f) ? (int)(clampf((t - 500.0f) / 900.0f) * 16.0f) : 0;
        cipher_dial((int)roundf(cx), (int)roundf(cy), (int)roundf(r), spin, lit, A, D, H);
    }
    if (punch > 0.02f) {
        for (int k = 0; k < 12; ++k) {
            float ang = k * (2 * PI / 12.0f) + 0.12f;
            float r0 = 46.0f + 6.0f * punch;
            float r1 = r0 + 13.0f * punch;
            line((int)(cx + cosf(ang) * r0), (int)(cy + sinf(ang) * r0),
                 (int)(cx + cosf(ang) * r1), (int)(cy + sinf(ang) * r1), 2, (k % 3) ? A : H);
        }
    }
    if (t >= 340.0f) {
        float rise = ease(clampf((t - 340.0f) / 360.0f));
        int sz = (int)roundf(76.0f - 16.0f * glide + 8.0f * punch);
        int by = (int)roundf(cy + (1.0f - rise) * 84.0f) - sz / 2;
        int bx = (int)roundf(cx) - sz / 2;
        buddy_pose_t p = t < 740.0f ? BUDDY_SLEEPING : t < 1060.0f ? BUDDY_SURPRISED :
                         t < 1520.0f ? BUDDY_HAPPY : t < 1860.0f ? BUDDY_WINK : BUDDY_CURIOUS;
        buddy(p, (uint32_t)t, bx, by, sz);
    }
    if (t >= 980.0f && t < 1880.0f) {
        float in = ease(clampf((t - 980.0f) / 360.0f));
        float out = ease(clampf((t - 1650.0f) / 230.0f));
        int dx = (int)roundf((1.0f - in) * 140.0f) + (int)roundf(out * 145.0f);
        text5(114 + dx, 30, "NULL", 2, 2, W, 1);
        text5(108 + dx, 52, "SPINACH", 2, 2, A, 1);
        if (t > 1200.0f) {
            pill(116 + dx, 78, "NULLKEY", H, B);
            text5(116 + dx, 96, "NO LOGS . V1", 1, 1, M, 0);
        }
        if (t > 1300.0f && t < 1760.0f) {
            sparkle(96, 26, 4 + (int)(2 * sinf(t * 0.02f)), W);
            sparkle(224, 18, 4, H);
        }
    }
}

/* =========================================================================
 * OTHER 16 SCREENS
 * ========================================================================= */

static const vault_entry_t *find_linked_totp_ui(const nk_ui_t *v, const char *acct_title)
{
    if (!v || !v->vault || !acct_title || !acct_title[0]) return NULL;
    char prefix[ENTRY_TITLE_MAX + 8];
    snprintf(prefix, sizeof prefix, "@LINK:%s", acct_title);
    size_t plen = strlen(prefix);
    for (uint16_t i = 0; i < v->vault->count; ++i) {
        const vault_entry_t *e = &v->vault->entries[i];
        if (!e->totp_secret[0]) continue;
        if (strncmp(e->note, prefix, plen) == 0 && (e->note[plen] == '\0' || e->note[plen] == '\n')) {
            return e;
        }
    }
    return NULL;
}

static int count_accts_ui(const nk_ui_t *v)
{
    int n = 0;
    if (!v || !v->vault) return 0;
    for (uint16_t i = 0; i < v->vault->count; ++i)
        if (v->vault->entries[i].type != ENTRY_TOTP_ONLY) ++n;
    return n;
}

static int count_totp_ui(const nk_ui_t *v)
{
    int n = 0;
    if (!v || !v->vault) return 0;
    for (uint16_t i = 0; i < v->vault->count; ++i)
        if (v->vault->entries[i].totp_secret[0]) ++n;
    return n;
}

static void extract_link_name(const char *note, char *out, size_t cap)
{
    out[0] = '\0';
    if (!note || strncmp(note, "@LINK:", 6) != 0) return;
    const char *p = note + 6;
    size_t j = 0;
    while (p[j] && p[j] != '\n' && j + 1 < cap) { out[j] = p[j]; ++j; }
    out[j] = '\0';
}

static void draw_setup(void)
{
    if (s->setup_step == 0) {
        topbar("SETUP 1/4 WELCOME", s->sd_ok ? "SD OK" : "NO SD", s->sd_ok ? A : H);
        buddy(s->sd_ok ? BUDDY_HAPPY : BUDDY_CONFUSED, s->pose_ms, 12, 32, 62);
        text5(84, 24, "HEY! IM NULLKEY.", 1, 1, A, 1);
        text5(84, 38, s->sd_ok ? "SD CARD: READY" : "SD CARD: MISSING!", 1, 1, s->sd_ok ? W : H, 0);
        char b[32];
        static const char *KDF_LBL[3] = { "50K ~2S", "100K ~4S", "150K ~6S" };
        snprintf(b, sizeof b, "LAYOUT: %s  (L)", nk_layout_code(s->layout));
        text5(84, 54, b, 1, 1, W, 0);
        snprintf(b, sizeof b, "UNLOCK: %s (K)", KDF_LBL[s->setup_kdf_choice % 3]);
        text5(84, 68, b, 1, 1, H, 0);
        snprintf(b, sizeof b, "SOUND : %s (FN+M)", s->sound_on ? "ON" : "MUTE");
        text5(84, 82, b, 1, 1, M, 0);
        text5(84, 96, s->sd_ok ? "ENTER TO SET MASTER" : "INSERT SD, PRESS R", 1, 1, A, 0);
        footer(s->sd_ok ? "L LAY  K SPEED  FN+M MUTE" : "R RETRY SD  FN+M MUTE", "ENTER >");
        return;
    }
    if (s->setup_step == 5) {
        topbar("SETUP 4/4 QUICK PIN", "OPT", H);
        buddy(BUDDY_WINK, s->pose_ms, 178, 30, 56);
        text5(8, 25, "FAST RAM RE-UNLOCK (4-6 DIG)", 1, 1, W, 0);
        text5(8, 38, "SESSION ONLY. LOST ON REBOOT", 1, 1, H, 0);
        text5(8, 49, "SD ALWAYS NEEDS MASTER PASS.", 1, 1, M, 0);
        box(8, 63, 160, 24, blend565(B, D, 0.9f));
        rect_outline(8, 63, 160, 24, A);
        text8(14, 71, s->input_buf[0] ? s->input_buf : "(digits or S skip)", s->input_buf[0] ? A : M, 7);
        text5(8, 95, "3 WRONG TRIES = FULL WIPE", 1, 1, M, 0);
        footer("ENTER SAVE PIN  S SKIP", "DONE >");
        return;
    }
    bool is_cf = (s->setup_step == 2);
    char bits[16];
    snprintf(bits, sizeof bits, "%u BIT", s->setup_bits);
    const char *ttl = is_cf ? "SETUP 3/4 CONFIRM" : "SETUP 2/4 MASTER";
    topbar(ttl, s->sd_ok ? "SD OK" : "NO SD", s->sd_ok ? A : H);
    text5(8, 24, is_cf ? "RE-TYPE TO CONFIRM (ESC VIEW)" : "1 PASS FOR ALL / ^R ROLL",
          1, 1, is_cf ? H : M, 0);
    box(6, 38, 166, 32, blend565(B, D, 0.9f));
    rect_outline(6, 38, 166, 32, is_cf ? H : A);
    const char *show = (!is_cf && s->setup_preview[0]) ? s->setup_preview : s->input_buf;
    size_t slen = strlen(show);
    if (slen > 22) {
        char line1[23];
        memcpy(line1, show, 22); line1[22] = '\0';
        text8(11, 44, line1, W, 7);
        text8(11, 56, show + 22, A, 7);
    } else {
        text8(11, 50, *show ? show : (!is_cf ? "(^R = diceware)" : "(type again)"), *show ? W : M, 7);
    }
    text5(8, 78, "ENTROPY", 1, 1, M, 0);
    box(56, 79, 114, 5, D);
    int bw = (int)(s->setup_bits * 114 / 80);
    if (bw > 114) bw = 114;
    box(56, 79, bw, 5, s->setup_bits >= 60 ? A : H);
    text5(8, 92, !is_cf ? "WRITE DOWN! / PBKDF2" : "ESC = VIEW & EDIT", 1, 1, M, 0);
    text5(132, 92, bits, 1, 1, s->setup_bits >= 60 ? A : H, 0);
    buddy(s->setup_bits >= 60 ? BUDDY_PROUD : BUDDY_THINKING, s->pose_ms, 178, 28, 58);
    text5(184, 92, s->setup_bits >= 60 ? "STRONG!" : "MIN 8 CH", 1, 1, s->setup_bits >= 60 ? A : H, 1);
    footer(!is_cf ? "^R ROLL  ESC BACK" : "ESC BACK  ENTER CREATE", "1-PASS");
}

static void draw_home(void)
{
    char tm[12];
    snprintf(tm, sizeof tm, "T-%02dS", s->lock_rem_sec);
    topbar("NULLKEY / HOME", tm, s->lock_rem_sec <= 10 ? H : A);

    bool s0 = (s->home_sel == 0);
    box(6, 26, 108, 80, s0 ? blend565(B, D, 0.95f) : blend565(B, D, 0.35f));
    rect_outline(6, 26, 108, 80, s0 ? A : D);
    if (s0) box(6, 26, 108, 3, A);
    pill(14, 34, "1", s0 ? A : D, s0 ? B : W);
    text5(14, 52, "PASSWORDS", 1, 1, s0 ? A : W, 1);
    char b[24];
    snprintf(b, sizeof b, "%d ACCOUNTS", count_accts_ui(s));
    text5(14, 68, b, 1, 1, M, 0);
    text5(14, 86, "LOGINS + NOTES", 1, 1, A, 0);
    buddy(s0 ? BUDDY_HAPPY : BUDDY_IDLE, s->pose_ms, 70, 32, 36);

    bool s1 = (s->home_sel == 1);
    box(126, 26, 108, 80, s1 ? blend565(B, D, 0.95f) : blend565(B, D, 0.35f));
    rect_outline(126, 26, 108, 80, s1 ? A : D);
    if (s1) box(126, 26, 108, 3, A);
    pill(134, 34, "2", s1 ? A : D, s1 ? B : W);
    text5(134, 52, "2FA AUTH", 1, 1, s1 ? A : W, 1);
    snprintf(b, sizeof b, "%d SEEDS", count_totp_ui(s));
    text5(134, 68, b, 1, 1, M, 0);
    text5(134, 86, "LIVE CODES", 1, 1, A, 0);
    padlock_icon(214, 36, A, false);
    footer("1/2 OPEN  ,/. MOVE  FN+P BLE", "^L WIPE");
}

static int total_entries(const nk_ui_t *v)
{
    return count_accts_ui(v);
}

static const vault_entry_t *entry_at(const nk_ui_t *v, int idx)
{
    if (idx < 0 || !v || !v->vault || idx >= v->vault->count) return NULL;
    return &v->vault->entries[idx];
}

static void draw_hub(void)
{
    box(0, 0, SCREEN_W, 18, blend565(B, D, 0.7f));
    box(3, 2, 128, 14, B);
    rect_outline(3, 2, 128, 14, A);
    text8(7, 5, ">", A, 6);
    scroll8(15, 5, 112, s->query, W, 6);
    static const char *CATS[4] = { "ALL", "PWD", "FAV", "NOTE" };
    pill(135, 3, CATS[s->cat_filter % 4], A, B);
    char xp[16];
    snprintf(xp, sizeof xp, "%s:%s", xport_short(), nk_layout_code(s->layout));
    pill(174, 3, xp, D, W);

    int row_y0 = s->rollback_warn ? 34 : 21;
    int vis_rows = s->rollback_warn ? 3 : 4;
    if (s->rollback_warn) {
        box(3, 21, 171, 11, H);
        text5(7, 23, "OLD VAULT BACKUP WARN!", 1, 1, B, 0);
    }

    int page_start = (s->sel / vis_rows) * vis_rows;
    if (s->hit_count == 0) {
        text5(10, 54, total_entries(s) == 0 ? "NO ACCOUNTS YET" : "NO MATCHES", 1, 1, H, 0);
        text5(10, 68, "^N ADD   OR   FN+P BLE", 1, 1, M, 0);
    } else {
        for (int k = 0; k < vis_rows; ++k) {
            int idx = page_start + k;
            if (idx >= s->hit_count) break;
            const vault_entry_t *e = s->vault ? &s->vault->entries[s->hits[idx]] : NULL;
            if (!e) continue;
            int y = row_y0 + k * 23;
            bool sel = (idx == s->sel);
            if (sel) { box(3, y, 171, 21, D); box(3, y, 2, 21, A); }
            text5(8, y + 4, sel ? ">" : "-", 1, 1, sel ? A : M, 0);
            scroll8(17, y + 2, 118, e->title, sel ? A : W, 7);
            if (e->flags & ENTRY_FLAG_FAV) sparkle(138, y + 6, 2, H);
            bool linked = (e->totp_secret[0] != '\0') || (find_linked_totp_ui(s, e->title) != NULL);
            if (linked) pill(146, y + 2, "2FA", sel ? A : blend565(B, D, 0.9f), sel ? B : H);
            const char *sub = e->username[0] ? e->username : (e->type == ENTRY_NOTE ? "(note)" : "(account)");
            scroll8(17, y + 12, 152, sub, M, 7);
        }
    }

    box(176, 20, 1, 92, D);
    char tm[12];
    snprintf(tm, sizeof tm, "T-%02d", s->lock_rem_sec);
    text5(180, 22, tm, 1, 1, s->lock_rem_sec <= 10 ? H : M, 0);
    char bt[10];
    const char *bsfx = s->batt_state == BATT_CHARGING ? "+" : (s->batt_state == BATT_FULL ? "F" : "");
    if (s->batt_pct >= 0) {
        unsigned bp = (unsigned)(s->batt_pct > 100 ? 100 : s->batt_pct);
        snprintf(bt, sizeof bt, "%u%%%s", bp % 101u, bsfx);
    } else strcpy(bt, "--%");
    text5(208, 22, bt, 1, 1, s->batt_state != BATT_DISCHARGING ? A : ((s->batt_pct >= 0 && s->batt_pct < 15) ? H : A), 0);

    bool has_totp = false;
    char code[16] = {0}, spaced[16] = {0};
    uint8_t rem = 0;
    if (s->hit_count > 0 && s->clk_src != CLK_UNSET && s->vault) {
        int hi = s->sel >= 0 && s->sel < s->hit_count ? s->sel : 0;
        const vault_entry_t *e = &s->vault->entries[s->hits[hi]];
        const vault_entry_t *te = e->totp_secret[0] ? e : find_linked_totp_ui(s, e->title);
        if (te && te->totp_secret[0]) {
            uint8_t period = te->totp_period ? te->totp_period : 30;
            has_totp = totp_generate(te->totp_secret, adj_utc_ui(),
                                     (totp_alg_t)te->totp_alg, te->totp_digits ? te->totp_digits : 6,
                                     period, code, sizeof code, &rem);
            if (has_totp) totp_format_spaced(code, spaced, sizeof spaced);
            buddy(has_totp && rem <= 5 ? BUDDY_NERVOUS : s->pose, s->pose_ms, 178, 30, 58);
            if (has_totp) {
                box(180, 90, 57, 21, D);
                rect_outline(180, 90, 57, 21, rem <= 5 ? H : A);
                text5(183, 94, spaced, 1, 1, rem <= 5 ? H : W, 0);
                box(184, 105, 49, 3, B);
                box(184, 105, (49 * rem) / period, 3, rem <= 5 ? H : A);
            }
        } else {
            buddy(s->pose, s->pose_ms, 178, 30, 58);
        }
    } else {
        buddy(s->pose, s->pose_ms, 178, 30, 58);
    }
    footer("ENTER OPEN  ^N NEW  ESC HOME", "PASSWORDS");
}

static void draw_detail(void)
{
    const vault_entry_t *e = entry_at(s, s->detail_idx);
    if (!e) return;
    char hdr[32];
    snprintf(hdr, sizeof hdr, "%s/%.9s", s->detail_is_totp ? "2FA" : "VLT", e->title);
    char xp[16];
    snprintf(xp, sizeof xp, "%s:%s", xport_short(), nk_layout_code(e->layout_ovr ? e->layout_ovr - 1 : s->layout));
    topbar(hdr, xp, W);

    const vault_entry_t *te = NULL;
    if (s->detail_is_totp) te = e;
    else if (e->totp_secret[0]) te = e;
    else te = find_linked_totp_ui(s, e->title);

    if (s->detail_is_totp) {
        char lk[ENTRY_TITLE_MAX];
        extract_link_name(e->note, lk, sizeof lk);
        text5(8, 24, "LINK", 1, 1, M, 0);
        scroll8(40, 23, 126, lk[0] ? lk : "(unlinked - press L)", lk[0] ? A : M, 7);
        text5(8, 38, "USER", 1, 1, M, 0);
        scroll8(40, 37, 126, e->username[0] ? e->username : "-", W, 7);
    } else {
        text5(8, 24, "USER", 1, 1, M, 0);
        scroll8(40, 23, 126, e->username[0] ? e->username : "-", W, 7);
        text5(8, 38, "PASS", 1, 1, M, 0);
        if (e->password[0]) {
            int d = (int)strlen(e->password); if (d > 12) d = 12;
            for (int i = 0; i < d; ++i) box(40 + i * 7, 40, 4, 4, W);
            pill(134, 36, "V", D, A);
        } else {
            text5(40, 38, "-", 1, 1, M, 0);
        }
    }

    char code[16] = {0}, spaced[16] = {0}; uint8_t rem = 0;
    text5(8, 54, "TOTP", 1, 1, M, 0);
    if (te && te->totp_secret[0]) {
        uint8_t period = te->totp_period ? te->totp_period : 30;
        if (s->clk_src == CLK_UNSET) {
            text5(40, 54, "NO CLOCK [S]", 1, 1, H, 0);
        } else if (totp_generate(te->totp_secret, adj_utc_ui(),
                                 (totp_alg_t)te->totp_alg, te->totp_digits ? te->totp_digits : 6,
                                 period, code, sizeof code, &rem)) {
            totp_format_spaced(code, spaced, sizeof spaced);
            int sx = (te->totp_digits == 8) ? 1 : 2;
            text5(40, sx == 1 ? 54 : 52, spaced, sx, 1, rem <= 5 ? H : A, 0);
            box(40, 62, 104, 3, D);
            box(40, 62, (104 * rem) / period, 3, rem <= 5 ? H : A);
            char sb[8]; snprintf(sb, sizeof sb, "%02uS", (unsigned)rem);
            text5(148, 58, sb, 1, 1, rem <= 5 ? H : M, 0);
        }
    } else {
        text5(40, 54, "NONE", 1, 1, D, 0);
    }

    if (s->detail_is_totp) {
        pill(8, 74, "4 TOTP", s->armed == ARM_TOTP ? A : D, s->armed == ARM_TOTP ? B : H);
        pill(60, 74, "L LINK", D, A);
        pill(8, 89, "E EDIT", D, M);
        pill(60, 89, "S SYNC", D, M);
    } else {
        pill(8, 74, "1 USER", s->armed == ARM_USER ? A : D, s->armed == ARM_USER ? B : W);
        pill(56, 74, "2 PASS", s->armed == ARM_PASS ? A : D, s->armed == ARM_PASS ? B : W);
        pill(104, 74, "3 FULL", s->armed == ARM_FULL ? A : D, s->armed == ARM_FULL ? B : W);
        if (te && te->totp_secret[0]) {
            pill(8, 89, "4 2FA", s->armed == ARM_TOTP ? A : D, s->armed == ARM_TOTP ? B : H);
        }
        pill(te ? 50 : 8, 89, "5 NOTE", s->armed == ARM_NOTE ? A : D, s->armed == ARM_NOTE ? B : M);
        pill(te ? 98 : 56, 89, "Q QR", D, M);
        pill(te ? 132 : 94, 89, "E", D, M);
    }

    box(170, 20, 1, 92, s->armed ? A : D);
    buddy(s->typing_active ? (buddy_pose_t)91 : s->armed ? BUDDY_DETERMINED : s->pose, s->pose_ms, 174, 24, 62);
    if (s->armed) {
        key_prop(178, 84, A, W);
        text5(194, 86, s->waiting_fresh_totp ? "WAIT.." : "ARMED", 1, 1, A, 1);
        char cb[16]; snprintf(cb, sizeof cb, "%uMS", (unsigned)s->cadence_ms);
        text5(178, 99, cb, 1, 1, H, 0);
    } else if (s->del_confirm) {
        text5(176, 92, "DEL AGAIN!", 1, 1, H, 1);
    } else {
        text5(178, 92, "D: ERASE", 1, 1, M, 0);
    }

    if (s->typing_active) {
        box(0, 114, SCREEN_W, 21, D);
        box(0, 114, (SCREEN_W * s->typing_pct) / 100, 21, A);
        text5(8, 121, "TYPING...", 1, 1, B, 1);
    } else if (s->armed) {
        box(0, 114, SCREEN_W, 21, A);
        char ab[40];
        snprintf(ab, sizeof ab, "ENTER TYPE VIA %s", xp);
        text5(8, 121, ab, 1, 1, B, 1);
        text5(178, 121, "ESC STOP", 1, 1, B, 0);
    } else if (s->detail_is_totp) {
        footer("4 TOTP  L LINK  E EDIT  D DEL", "ESC BACK");
    } else {
        footer(te ? "1-5 ARM  V PEEK  Q QR  E EDIT" : "1-3/5 ARM  V PEEK  Q QR  E", "ESC BACK");
    }
}

static void draw_totp_wall(void)
{
    topbar("2FA / AUTH MENU", nk_clk_name(s->clk_src), s->clk_src == CLK_UNSET ? H : A);
    int idxs[VAULT_MAX_ENTRIES];
    int tc = 0;
    if (s->vault) {
        for (uint16_t i = 0; i < s->vault->count && tc < (int)VAULT_MAX_ENTRIES; ++i)
            if (s->vault->entries[i].totp_secret[0]) idxs[tc++] = i;
    }
    if (tc == 0) {
        buddy(BUDDY_CURIOUS, s->pose_ms, 18, 36, 62);
        text5(92, 38, "NO 2FA SEEDS YET", 1, 1, W, 0);
        text5(92, 54, "^N: ADD 2FA KEY", 1, 1, A, 0);
        text5(92, 68, "L : LINK TO ACCOUNT", 1, 1, H, 0);
        text5(92, 82, "S : SYNC UTC CLOCK", 1, 1, M, 0);
        footer("^N ADD  S SYNC  FN+P BLE", "ESC HOME");
        return;
    }
    if (s->clk_src == CLK_UNSET) {
        buddy(BUDDY_CONFUSED, s->pose_ms, 18, 36, 62);
        text5(92, 34, "CLOCK UNSET", 2, 1, H, 1);
        text5(92, 54, "TOTP NEEDS UTC TIME.", 1, 1, W, 0);
        text5(92, 68, "PRESS S TO SYNC CLOCK", 1, 1, A, 0);
        text5(92, 82, "OR ^N ADD MORE KEYS", 1, 1, M, 0);
        footer("S SYNC  ^N ADD  L LINK", "ESC HOME");
        return;
    }
    int sel = s->totp_sel;
    if (sel >= tc) sel = tc - 1;
    if (sel < 0) sel = 0;
    int start = (sel / 3) * 3;
    bool any_urgent = false;
    for (int k = 0; k < 3; ++k) {
        int i = start + k;
        if (i >= tc) break;
        const vault_entry_t *e = &s->vault->entries[idxs[i]];
        char code[16] = {0}, spaced[16] = {0}; uint8_t rem = 0;
        uint8_t period = e->totp_period ? e->totp_period : 30;
        (void)totp_generate(e->totp_secret, adj_utc_ui(),
                            (totp_alg_t)e->totp_alg, e->totp_digits ? e->totp_digits : 6,
                            period, code, sizeof code, &rem);
        totp_format_spaced(code, spaced, sizeof spaced);
        bool urgent = rem <= 5;
        if (urgent) any_urgent = true;
        int y = 23 + k * 29;
        box(4, y, 168, 25, i == sel ? blend565(B, D, 0.9f) : blend565(B, D, 0.35f));
        rect_outline(4, y, 168, 25, urgent ? H : (i == sel ? A : D));
        char nm[8];
        strncpy(nm, e->title, 7); nm[7] = '\0';
        text5(9, y + 6, nm, 1, 1, urgent ? H : W, 0);
        int sx = (e->totp_digits == 8) ? 1 : 2;
        text5(53, sx == 1 ? y + 7 : y + 5, spaced, sx, 1, urgent ? H : A, 0);
        char sb[8]; snprintf(sb, sizeof sb, "%02uS", (unsigned)rem);
        text5(149, y + 6, sb, 1, 1, urgent ? H : M, 0);
        box(10, y + 18, 156, 3, B);
        box(10, y + 18, (156 * rem) / period, 3, urgent ? H : A);
    }
    box(177, 23, 1, 86, D);
    buddy(any_urgent ? BUDDY_NERVOUS : BUDDY_WORKING, s->pose_ms, 179, 28, 58);
    text5(184, 88, any_urgent ? "HURRY!" : "READY", 1, 1, any_urgent ? H : A, 1);
    uint64_t local = adj_utc_ui();
    int hh = (int)((local / 3600) % 24), mm = (int)((local / 60) % 60);
    char clk[16]; snprintf(clk, sizeof clk, "%02d:%02d UTC", hh, mm);
    text5(181, 100, clk, 1, 1, M, 0);
    footer("^N ADD  L LINK  S SYNC  ENTER", "2FA");
}

static void draw_link_pick(void)
{
    topbar("LINK 2FA -> ACCOUNT", "LINK", A);
    int idxs[VAULT_MAX_ENTRIES];
    int ac = 0;
    if (s->vault) {
        for (uint16_t i = 0; i < s->vault->count && ac < (int)VAULT_MAX_ENTRIES; ++i)
            if (s->vault->entries[i].type != ENTRY_TOTP_ONLY) idxs[ac++] = i;
    }
    int total = 1 + ac;
    int sel = s->link_sel;
    if (sel >= total) sel = total - 1;
    if (sel < 0) sel = 0;
    int start = (sel / 4) * 4;
    for (int k = 0; k < 4; ++k) {
        int i = start + k;
        if (i >= total) break;
        int y = 24 + k * 21;
        bool cur = (i == sel);
        if (cur) { box(4, y, 232, 18, D); box(4, y, 2, 18, A); }
        if (i == 0) {
            text5(12, y + 5, "(NONE / UNLINK)", 1, 1, cur ? H : M, 0);
        } else {
            const vault_entry_t *ae = &s->vault->entries[idxs[i - 1]];
            scroll8(12, y + 5, 130, ae->title, cur ? A : W, 7);
            scroll8(146, y + 5, 84, ae->username, M, 6);
        }
    }
    footer(";/. MOVE   ENTER LINK", "ESC BACK");
}

static void draw_add_edit(void)
{
    if (s->edit_is_totp) {
        topbar(s->edit_idx < 0 ? "NEW 2FA SEED" : "EDIT 2FA SEED", "2FA", H);
        static const char *TLAB[6] = { "TITLE", "USER", "TOTP B32", "ALG/DIG", "NOTE", "SAVE" };
        const char *algs[3] = { "SHA1", "SHA256", "SHA512" };
        int page = (s->edit_field / 4) * 4;
        for (int k = 0; k < 4; ++k) {
            int fi = page + k;
            if (fi >= 6) break;
            int y = 23 + k * 22;
            bool cur = (fi == s->edit_field);
            if (cur) box(4, y, 232, 19, D);
            text5(8, y + 6, TLAB[fi], 1, 1, cur ? A : M, 0);
            char val[96] = {0};
            switch (fi) {
            case 0: strncpy(val, s->draft.title, 90); break;
            case 1: strncpy(val, s->draft.username, 90); break;
            case 2: snprintf(val, sizeof val, "%.90s", s->draft.totp_secret); break;
            case 3: snprintf(val, sizeof val, "%s %uD %uS", algs[s->draft.totp_alg % 3],
                             (unsigned)(s->draft.totp_digits ? s->draft.totp_digits : 6),
                             (unsigned)(s->draft.totp_period ? s->draft.totp_period : 30)); break;
            case 4: snprintf(val, sizeof val, "%.90s", s->draft.note); break;
            case 5: strcpy(val, "[ ENTER TO SAVE ]"); break;
            }
            scroll8(64, y + 6, 168, val, cur ? W : M, 7);
        }
        footer("FN+;/.  D:DIG  P:PER  SPACE", "ESC DROP");
        return;
    }
    topbar(s->edit_idx < 0 ? "NEW ACCOUNT" : "EDIT ACCOUNT", "^G GEN", A);
    static const char *LABELS[7] = {
        "TYPE", "TITLE", "USER", "PASS", "NOTE", "FAV", "SAVE"
    };
    int page = (s->edit_field / 4) * 4;
    for (int k = 0; k < 4; ++k) {
        int fi = page + k;
        if (fi >= 7) break;
        int y = 23 + k * 22;
        bool cur = (fi == s->edit_field);
        if (cur) box(4, y, 232, 19, D);
        text5(8, y + 6, LABELS[fi], 1, 1, cur ? A : M, 0);
        char val[96] = {0};
        switch (fi) {
        case 0: strcpy(val, s->draft.type == ENTRY_NOTE ? "NOTE" : "LOGIN"); break;
        case 1: strncpy(val, s->draft.title, 90); break;
        case 2: strncpy(val, s->draft.username, 90); break;
        case 3: snprintf(val, sizeof val, "%.90s", s->draft.password); break;
        case 4: snprintf(val, sizeof val, "%.90s", s->draft.note); break;
        case 5: strcpy(val, (s->draft.flags & ENTRY_FLAG_FAV) ? "YES +" : "NO"); break;
        case 6: strcpy(val, "[ ENTER TO SAVE ]"); break;
        }
        scroll8(64, y + 6, 168, val, cur ? W : M, 7);
    }
    footer("FN+;/. MOVE  ^G GEN PASS", "ESC DROP");
}

static void draw_reveal_qr(void)
{
    const vault_entry_t *e = entry_at(s, s->detail_idx);
    if (!e) return;
    char tm[8]; snprintf(tm, sizeof tm, "%02uS", (unsigned)s->reveal_rem_sec);
    topbar(s->qr_mode ? "QR / FALLBACK" : "REVEAL / CHUNKS", tm, H);

    if (s->qr_mode) {
        if (s->qr && s->qr->size > 0) {
            int scale = s->qr->size <= 25 ? 3 : 2;
            int qpx = s->qr->size * scale;
            int ox = 66 - qpx / 2;
            int oy = 66 - qpx / 2;
            if (oy < 24) oy = 24;
            box(ox - 6, oy - 6, qpx + 12, qpx + 12, W);
            for (int r = 0; r < s->qr->size; ++r)
                for (int c = 0; c < s->qr->size; ++c)
                    if (s->qr->modules[r * s->qr->size + c])
                        box(ox + c * scale, oy + r * scale, scale, scale, RGB(0, 0, 0));
        } else {
            text5(16, 60, "TOO LONG FOR QR", 1, 1, H, 0);
        }
        buddy(BUDDY_SHY, s->pose_ms, 164, 28, 60);
        text5(154, 92, "SCAN PRIVATELY", 1, 1, M, 0);
        footer("V CHUNKS   ESC HIDE", "AUTO-OFF");
        return;
    }

    text5(8, 25, "CHUNKED VIEW (0=NUM  O=LET)", 1, 1, M, 0);
    box(6, 40, 166, 52, blend565(B, D, 0.85f));
    rect_outline(6, 40, 166, 52, A);
    const char *pw = e->password;
    int cx = 14, cy = 49;
    for (int i = 0; pw[i] && cy <= 78; ++i) {
        unsigned char ch = (unsigned char)pw[i];
        uint16_t cc = (ch >= '0' && ch <= '9') ? A :
                      ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) ? W : H;
        char s1[2] = {(char)ch, '\0'};
        text8(cx, cy, s1, cc, 8);
        cx += 9;
        if (((i + 1) % 4) == 0) cx += 8;
        if (cx > 158) { cx = 14; cy += 15; }
    }
    text5(8, 99, "NUM", 1, 1, A, 0);
    text5(34, 99, "SYM", 1, 1, H, 0);
    text5(60, 99, "LET", 1, 1, W, 0);
    box(92, 100, 80, 4, D);
    box(92, 100, (80 * s->reveal_rem_sec) / 15, 4, H);
    buddy(BUDDY_SHY, s->pose_ms, 178, 28, 58);
    text5(184, 92, "HUSHED", 1, 1, M, 0);
    footer("V HIDE NOW  Q SHOW QR", "AUTO-OFF");
}

static void draw_transport(void)
{
    topbar("TRANSPORT / HID", s->ble_pairing ? "LE SC" : xport_short(), A);
    if (s->ble_pairing) {
        char sl[20];
        snprintf(sl, sizeof sl, "SLOT %d", (int)s->ble_slot + 1);
        pill(6, 24, sl, A, B);
        box(6, 42, 156, 48, blend565(B, D, 0.85f));
        rect_outline(6, 42, 156, 48, A);
        text5(14, 49, "CONFIRM ON HOST", 1, 1, M, 0);
        char pk[12];
        snprintf(pk, sizeof pk, "%03u %03u", (unsigned)(s->ble_passkey / 1000), (unsigned)(s->ble_passkey % 1000));
        text5(14, 63, pk, 2, 2, W, 1);
        text5(14, 97, "ENCRYPTED BOND ONLY", 1, 1, A, 0);
        circle_arc(204, 52, 26, 1.0f, -2.5f, -0.6f, A);
        circle_arc(204, 52, 32, 1.0f, -2.3f, -0.8f, H);
        buddy(BUDDY_LISTENING, s->pose_ms, 173, 32, 62);
        text5(178, 97, "WAITING..", 1, 1, H, 0);
        footer("NO JUST-WORKS FALLBACK", "ESC ABORT");
        return;
    }

    pill(8, 26, "1 USB HID", s->transport == XPORT_USB ? A : D, s->transport == XPORT_USB ? B : W);
    pill(80, 26, "2 BLE HID", s->transport == XPORT_BLE ? A : D, s->transport == XPORT_BLE ? B : W);
    pill(152, 26, "3 AIRGAP", s->transport == XPORT_AIRGAP ? A : D, s->transport == XPORT_AIRGAP ? B : W);

    char b[48];
    snprintf(b, sizeof b, "LAYOUT  %s   (L CYCLE)", nk_layout_code(s->layout));
    text5(8, 48, b, 1, 1, W, 0);
    snprintf(b, sizeof b, "CADENCE %uMS  (D CYCLE)", (unsigned)s->cadence_ms);
    text5(8, 60, b, 1, 1, M, 0);
    if (s->transport == XPORT_BLE) {
        snprintf(b, sizeof b, "BT: %.10s C:%d A:%d S:%d",
                 s->ble_name[0] ? s->ble_name : "WAIT",
                 s->ble_connected ? 1 : 0,
                 (s->ble_encrypted && s->ble_authenticated) ? 1 : 0,
                 s->ble_subscribed ? 1 : 0);
        text5(8, 72, b, 1, 1, (s->ble_subscribed && s->ble_authenticated) ? A : H, 0);
    } else {
        snprintf(b, sizeof b, "B BOOT:%s  U USB:%s",
                 s->prefer_ble_boot ? "BLE" : "USB",
                 s->usb_pure_hid ? "PURE" : "SYNC");
        text5(8, 72, b, 1, 1, H, 0);
    }
    text5(8, 84, s->forget_confirm ? "PRESS F AGAIN TO FORGET ALL" :
          (s->transport == XPORT_BLE ? "BT SLOTS (S CYCLE):" : "BT SLOTS (BLE OFF):"),
          1, 1, s->forget_confirm ? H : (s->transport == XPORT_BLE ? M : D), 0);
    for (int i = 0; i < 3; ++i) {
        char lbl[16];
        snprintf(lbl, sizeof lbl, "%d:%s", i + 1,
                 s->ble_slot_bonded[i] ? "BOND" : (s->transport == XPORT_BLE ? "FREE" : "OFF"));
        uint16_t pbg = (s->transport == XPORT_BLE && i == s->ble_slot) ? A : D;
        uint16_t pfg = (s->transport == XPORT_BLE) ? (i == s->ble_slot ? B : W) : M;
        pill(8 + i * 54, 96, lbl, pbg, pfg);
    }
    buddy(s->transport == XPORT_BLE ? BUDDY_LISTENING : BUDDY_IDLE, s->pose_ms, 180, 46, 52);
    footer(s->transport == XPORT_BLE ? "R ADV  S SLOT  B BOOT  F CLR" : "1/2/3  B BOOT  U USB  L LAY", "ESC");
}

static void draw_clock_sync(void)
{
    topbar("CLOCK / UTC SYNC", nk_clk_name(s->clk_src), s->clk_src == CLK_UNSET ? H : A);
    static const char *OPTS[4] = {
        "1  AUTO I2C RTC (DS3231/BM8563)",
        "2  USB CDC TIME SYNC (FALLBACK)",
        "3  MANUAL YYYY-MM-DD HH:MM UTC",
        "4  BLE SYNC (AUTO-SYNC + BULK)",
    };
    for (int i = 0; i < 4; ++i) {
        int y = 24 + i * 19;
        bool cur = (i == s->clk_cursor);
        if (cur) box(4, y - 2, 232, 16, D);
        text5(9, y + 2, cur ? ">" : "-", 1, 1, cur ? A : M, 0);
        text5(20, y + 2, OPTS[i], 1, 1, cur ? A : W, 0);
    }
    if (s->clk_cursor == 2) {
        box(6, 98, 166, 13, blend565(B, D, 0.85f));
        rect_outline(6, 98, 166, 13, A);
        text8(10, 100, s->manual_time, W, 7);
    } else if (s->portal_mode_boot) {
        text5(8, 101, "BLE PORTAL ACTIVE (FN+P)", 1, 1, A, 0);
    } else if (s->clock_rollback_warn) {
        text5(8, 101, "CLOCK ROLLBACK DETECTED!", 1, 1, H, 0);
    }
    footer(s->clk_cursor == 2 ? "FN+;/. MOVE  ENTER SET" : "ENTER RUN   ;/. SELECT", "ESC BACK");
}

static void draw_menu(void)
{
    topbar("NULLKEY / MENU", "NS / V1", A);
    char items[14][26];
    snprintf(items[0], 26, "SKIN     %s", nk_skin_name(s->lock_skin));
    snprintf(items[1], 26, "PALETTE  100 (FN+C)");
    snprintf(items[2], 26, "BLE SYNC   (FN+P)");
    snprintf(items[3], 26, "BT/USB   %s (FN+B)", xport_short());
    snprintf(items[4], 26, "LAYOUT   %s", nk_layout_code(s->layout));
    snprintf(items[5], 26, "AUTOLOCK %uS", (unsigned)s->lock_timeout_sec);
    if (s->screen_timeout_sec > 0) snprintf(items[6], 26, "SCRN OFF %uS", (unsigned)s->screen_timeout_sec);
    else snprintf(items[6], 26, "SCRN OFF OFF");
    snprintf(items[7], 26, "HIDE LEN %s", s->hide_pass_len ? "ON" : "OFF");
    snprintf(items[8], 26, "SOUND FX %s (FN+M)", s->sound_on ? "ON" : "OFF");
    snprintf(items[9], 26, "MOTION   %s", s->reduced_motion ? "REDUCED" : "FULL");
    snprintf(items[10], 26, "BUDDY    100 (FN+G)");
    snprintf(items[11], 26, "CLOCK    %s", nk_clk_name(s->clk_src));
    snprintf(items[12], 26, "QUICK GUIDE / HELP");
    snprintf(items[13], 26, "RESET / NEW VAULT");

    int page = (s->menu_sel / 5) * 5;
    for (int k = 0; k < 5; ++k) {
        int i = page + k;
        if (i >= 14) break;
        int y = 24 + k * 17;
        bool cur = (i == s->menu_sel);
        if (cur) box(4, y - 2, 166, 15, D);
        text5(8, y + 2, cur ? ">" : "-", 1, 1, cur ? A : M, 0);
        text5(18, y + 2, items[i], 1, 1, cur ? A : (i == 13 ? H : W), 0);
    }
    /* Right diagnostics card */
    box(174, 22, 62, 86, blend565(B, D, 0.45f));
    rect_outline(174, 22, 62, 86, D);
    char d[20];
    snprintf(d, sizeof d, "RAM %uK", (unsigned)(s->free_heap / 1024));
    text5(178, 28, d, 1, 1, A, 0);
    if (s->batt_pct >= 0) {
        const char *bsfx = s->batt_state == BATT_CHARGING ? "+" : (s->batt_state == BATT_FULL ? "F" : "");
        snprintf(d, sizeof d, "BAT %d%%%s", s->batt_pct, bsfx);
    } else strcpy(d, "BAT --%");
    text5(178, 41, d, 1, 1, s->batt_state != BATT_DISCHARGING ? A : W, 0);
    if (s->batt_mv > 0) snprintf(d, sizeof d, "%d.%02dV", s->batt_mv / 1000, (s->batt_mv % 1000) / 10);
    else strcpy(d, "SW:ON=C");
    text5(178, 54, d, 1, 1, s->batt_state != BATT_DISCHARGING ? A : M, 0);
    text5(178, 67, s->sd_ok ? "SD  OK" : "SD  NO", 1, 1, s->sd_ok ? A : H, 0);
    text5(178, 80, s->imu_state == IMU_READY ? "IMU OK" : s->imu_state == IMU_NO_CONFIG ? "IMU NC" : "IMU --", 1, 1, M, 0);
    text5(178, 93, s->batt_state == BATT_CHARGING ? "CHG ON" : (s->batt_state == BATT_FULL ? "CHG FUL" : "NO LOGS"),
          1, 1, s->batt_state != BATT_DISCHARGING ? A : H, 0);
    footer("ENTER APPLY/OPEN  ;/. MOVE", "ESC BACK");
}

static void draw_colors(void)
{
    for (int i = 0; i < NK_PALETTE_COUNT; ++i) {
        int r = i / 10, c = i % 10;
        int x = 4 + c * 11, y = 4 + r * 11;
        box(x, y, 10, 10, PALETTES[i].accent);
        box(x + 6, y + 6, 4, 4, PALETTES[i].counter);
        if (i == s->theme_choice) rect_outline(x - 1, y - 1, 12, 12, W);
    }
    char idx[20];
    snprintf(idx, sizeof idx, "%03d / 100", s->theme_choice + 1);
    text5(122, 10, idx, 1, 1, A, 0);
    text5(122, 22, nk_palette_family(s->theme_choice), 1, 1, H, 0);
    text5(122, 36, nk_palette_name(s->theme_choice), 2, 1, W, 1);
    buddy(BUDDY_HAPPY, s->pose_ms, 150, 52, 54);
    footer("ARROWS MOVE   ENTER SAVE", "ESC CANCEL");
}

static void draw_faces(void)
{
    topbar("BUDDY / 100 FACES", "GALLERY", A);
    cipher_dial(58, 66, 38, 0.0007f * (float)s->ms, 12, A, D, H);
    buddy(s->pose, s->pose_ms, 22, 30, 72);
    char z[24];
    snprintf(z, sizeof z, "FACE %03u / 100", (unsigned)s->pose + 1);
    text5(118, 28, z, 1, 1, A, 0);
    text5(118, 46, buddy_pose_name(s->pose), 2, 1, W, 1);
    text5(118, 76, ", /  STEP 1", 1, 1, H, 0);
    text5(118, 90, "; .  STEP 10", 1, 1, M, 0);
    footer("ESC BACK", "NULLSPINACH");
}

static void draw_ble_portal(void)
{
    char tm[12];
    snprintf(tm, sizeof tm, "%u:%02u", (unsigned)(s->portal_rem_sec / 60), (unsigned)(s->portal_rem_sec % 60));
    topbar("BLE / SYNC PORTAL", tm, A);

    bool paired = s->ble_connected && s->ble_encrypted && s->ble_authenticated;
    text5(8, 24, "APP ", 1, 1, M, 0);
    text8(40, 23, "BLUEFY / CHROME", A, 7);
    text5(8, 37, "DEV ", 1, 1, M, 0);
    text5(40, 38, s->ble_name[0] ? s->ble_name : "NullKey", 1, 1, W, 0);
    text5(8, 50, "LINK", 1, 1, M, 0);
    const char *lnk = s->portal_authed ? "LINKED / WIFI KEPT" :
                      (s->portal_sub ? "SUBSCRIBED - PIN" :
                      (paired ? "PAIRED - OPEN APP" :
                      (s->ble_pairing ? "CONFIRM PASSKEY" : "ADVERTISING BLE")));
    text5(40, 51, lnk, 1, 1, (s->portal_authed || paired) ? A : H, 0);

    box(6, 65, 160, 34, blend565(B, D, 0.85f));
    rect_outline(6, 65, 160, 34, s->ble_pairing ? A : H);
    if (s->ble_pairing) {
        /* Disambiguate LE SC link passkey from the 6-digit Portal PIN! */
        text5(12, 70, "BLE LINK KEY (IOS)", 1, 1, A, 0);
        char pk[12];
        snprintf(pk, sizeof pk, "%03u %03u", (unsigned)(s->ble_passkey / 1000), (unsigned)(s->ble_passkey % 1000));
        text5(12, 81, pk, 2, 1, W, 1);
    } else if (paired) {
        text5(12, 70, "PORTAL PIN", 1, 1, M, 0);
        char pk[12];
        snprintf(pk, sizeof pk, "%.3s %.3s", s->portal_pin, s->portal_pin + 3);
        text5(12, 81, pk, 2, 1, W, 1);
        text5(112, 83, s->portal_authed ? "LINKED" : "WAIT", 1, 1, s->portal_authed ? A : H, 0);
    } else {
        text5(12, 72, "TAP CONNECT IN APP", 1, 1, W, 0);
        text5(12, 85, "SC+MITM ONLY", 1, 1, A, 0);
    }
    buddy(s->portal_authed ? BUDDY_WORKING : (s->ble_pairing ? BUDDY_LISTENING : BUDDY_HAPPY), s->pose_ms, 174, 28, 60);
    text5(176, 92, "NO CABLE", 1, 1, M, 0);
    if (s->portal_diag[0]) text5(6, 102, s->portal_diag, 1, 1, M, 0);
    footer("FN+P OR ESC: EXIT PORTAL", "WIFI OK");
}

static void draw_guide(void)
{
    char pg[10];
    snprintf(pg, sizeof pg, "%u / 3", (unsigned)(s->guide_page % 3) + 1);
    topbar("NULLKEY / GUIDE", pg, A);
    buddy(s->guide_page == 0 ? BUDDY_HAPPY : s->guide_page == 1 ? BUDDY_WORKING : BUDDY_PROUD, s->pose_ms, 178, 28, 56);
    if (s->guide_page == 0) {
        text5(8, 24, "1. ADD PASSWORDS & 2FA", 1, 1, A, 1);
        text5(8, 42, "FN+P  : BLE SYNC PORTAL", 1, 1, W, 0);
        text5(8, 54, "        BULK + 2FA, NO CABLE!", 1, 1, M, 0);
        text5(8, 68, "CTRL+N: ADD ON CARDPUTER", 1, 1, W, 0);
        text5(8, 82, "USB   : PC COMPANION IMPORT", 1, 1, W, 0);
        text5(8, 96, "L IN 2FA LINKS TO ACCOUNT", 1, 1, H, 0);
    } else if (s->guide_page == 1) {
        text5(8, 24, "2. TYPE & LIVE 2FA CODES", 1, 1, A, 1);
        text5(8, 42, "OPEN ENTRY -> PRESS:", 1, 1, M, 0);
        text5(8, 55, "1 USER   2 PASS   3 FULL", 1, 1, W, 0);
        text5(8, 68, "4 TOTP   5 NOTE -> ENTER", 1, 1, A, 0);
        text5(8, 82, "V REVEAL 15S  |  Q QR CODE", 1, 1, W, 0);
        text5(8, 96, "FN+T : ALL LIVE 2FA WALL", 1, 1, H, 0);
    } else {
        text5(8, 24, "3. SAFETY & SHORTCUTS", 1, 1, A, 1);
        text5(8, 42, "FN+M  : MUTE / UNMUTE SOUND", 1, 1, W, 0);
        text5(8, 55, "FN+B/K: BT ON-OFF / IOS KBD", 1, 1, W, 0);
        text5(8, 68, "FN+H  : MENU, SKIN & GUIDE", 1, 1, W, 0);
        text5(8, 82, "CTRL+L: FULL RAM WIPE LOCK", 1, 1, H, 0);
        text5(8, 96, "SYNC CLOCK FOR 2FA (S KEY)", 1, 1, M, 0);
    }
    footer("ENTER/RIGHT NEXT  ESC SKIP", "HELP");
}

static void draw_reset_vault(void)
{
    topbar("RESET / NEW VAULT", "WARN", H);
    buddy(BUDDY_WARNING, s->pose_ms, 178, 30, 56);
    text5(8, 26, "MOVES CURRENT VAULT TO", 1, 1, W, 0);
    text5(8, 38, "/SD/NULLKEY.OLD (SAFE BACKUP)", 1, 1, M, 0);
    text5(8, 52, "TYPE 'RESET' + ENTER:", 1, 1, H, 0);
    box(8, 66, 156, 22, blend565(B, H, 0.14f));
    rect_outline(8, 66, 156, 22, H);
    text8(14, 73, s->input_buf, W, 8);
    text5(8, 96, "STARTS FRESH SETUP WIZARD", 1, 1, A, 0);
    footer("ENTER CONFIRM", "ESC CANCEL");
}

void ui_paint(const nk_ui_t *v, int stripe_y, uint16_t pixels[SCREEN_W * STRIPE_H])
{
    s = v;
    buf = pixels;
    s_top = stripe_y;
    s_left = 0;
    s_right = SCREEN_W;

    use_pal(v->screen == SCR_COLORS ? v->theme_choice : v->theme);
    box(0, 0, SCREEN_W, SCREEN_H, B);

    switch (v->screen) {
    case SCR_BOOT: draw_boot(); break;
    case SCR_LOCK:
        if (v->verifying) draw_lock_verifying_overlay();
        else if (v->backoff_ms > 0) draw_lock_denied_overlay();
        else if (!v->sd_ok) draw_lock_special_msg("NO SD", "INSERT FAT32 CARD", "OR PRESS R TO RETRY", "R RETRY SD");
        else if (v->pin_lock_active) draw_lock_pin_overlay();
        else if (v->vault_corrupt) draw_lock_special_msg("DAMAGED", "GCM AUTH FAILED", v->bak_exists ? "R: TRY .BAK BACKUP" : "NO .BAK AVAILABLE", v->bak_exists ? "R RESTORE .BAK" : "CHECK SD CARD");
        else {
            switch (v->lock_skin % NK_SKIN_COUNT) {
            case 0: draw_lock_skin_cipher(); break;
            case 1: draw_lock_skin_terminal(); break;
            case 2: draw_lock_skin_bunker(); break;
            case 3: draw_lock_skin_imprint(); break;
            case 4: draw_lock_skin_window(); break;
            default: draw_lock_skin_voltage(); break;
            }
        }
        break;
    case SCR_SETUP:       draw_setup(); break;
    case SCR_HOME:        draw_home(); break;
    case SCR_HUB:         draw_hub(); break;
    case SCR_DETAIL:      draw_detail(); break;
    case SCR_TOTP_WALL:   draw_totp_wall(); break;
    case SCR_LINK_PICK:   draw_link_pick(); break;
    case SCR_ADD_EDIT:    draw_add_edit(); break;
    case SCR_REVEAL_QR:   draw_reveal_qr(); break;
    case SCR_TRANSPORT:   draw_transport(); break;
    case SCR_CLOCK_SYNC:  draw_clock_sync(); break;
    case SCR_MENU:        draw_menu(); break;
    case SCR_COLORS:      draw_colors(); break;
    case SCR_FACES:       draw_faces(); break;
    case SCR_BLE_PORTAL:  draw_ble_portal(); break;
    case SCR_GUIDE:       draw_guide(); break;
    case SCR_RESET_VAULT: draw_reset_vault(); break;
    }
}
