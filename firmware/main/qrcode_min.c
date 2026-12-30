#include "qrcode_min.h"

#include <string.h>

/* ISO/IEC 18004 Level-L, single RS block, Versions 1..5 */
typedef struct {
    uint8_t ver, size, data_cw, ec_cw, align;
} qr_spec_t;

static const qr_spec_t QR_SPECS[5] = {
    {1, 21,  19,  7,  0},
    {2, 25,  34, 10, 18},
    {3, 29,  55, 15, 22},
    {4, 33,  80, 20, 26},
    {5, 37, 108, 26, 30},
};

static uint8_t gf_mul(uint8_t x, uint8_t y)
{
    uint8_t r = 0;
    for (int i = 7; i >= 0; --i) {
        r = (uint8_t)((r << 1) ^ ((r >> 7) * 0x1Du));
        r ^= (uint8_t)(((y >> i) & 1u) * x);
    }
    return r;
}

static void rs_compute_divisor(uint8_t deg, uint8_t *out)
{
    memset(out, 0, deg);
    out[deg - 1] = 1;
    uint8_t root = 1;
    for (uint8_t i = 0; i < deg; ++i) {
        for (uint8_t j = 0; j < deg; ++j) {
            out[j] = gf_mul(out[j], root);
            if (j + 1 < deg) out[j] ^= out[j + 1];
        }
        root = gf_mul(root, 0x02);
    }
}

static void rs_remainder(const uint8_t *data, size_t data_len,
                         const uint8_t *gen, uint8_t deg, uint8_t *out)
{
    memset(out, 0, deg);
    for (size_t i = 0; i < data_len; ++i) {
        uint8_t factor = (uint8_t)(data[i] ^ out[0]);
        memmove(out, out + 1, deg - 1);
        out[deg - 1] = 0;
        for (uint8_t j = 0; j < deg; ++j) out[j] ^= gf_mul(gen[j], factor);
    }
}

static void set_mod(qr_code_t *q, uint8_t *is_func, int x, int y, int dark, int func)
{
    if (x < 0 || y < 0 || x >= q->size || y >= q->size) return;
    int idx = y * q->size + x;
    q->modules[idx] = dark ? 1 : 0;
    if (func && is_func) is_func[idx] = 1;
}

static void draw_finder(qr_code_t *q, uint8_t *is_func, int cx, int cy)
{
    for (int dy = -4; dy <= 4; ++dy) {
        for (int dx = -4; dx <= 4; ++dx) {
            int dist = dx < 0 ? -dx : dx;
            int dy_a = dy < 0 ? -dy : dy;
            if (dy_a > dist) dist = dy_a;
            int x = cx + dx, y = cy + dy;
            if (x >= 0 && y >= 0 && x < q->size && y < q->size) {
                int dark = (dist != 2 && dist != 4);
                set_mod(q, is_func, x, y, dark, 1);
            }
        }
    }
}

static void draw_align(qr_code_t *q, uint8_t *is_func, int cx, int cy)
{
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            int adx = dx < 0 ? -dx : dx;
            int ady = dy < 0 ? -dy : dy;
            int dist = adx > ady ? adx : ady;
            set_mod(q, is_func, cx + dx, cy + dy, dist != 1, 1);
        }
    }
}

static void draw_format_bits(qr_code_t *q, uint8_t *is_func, int mask)
{
    /* ECC Level L = 01 (2 bits), mask = 3 bits */
    int data = (1 << 3) | mask;
    int rem = data;
    for (int i = 0; i < 10; ++i) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    int bits = ((data << 10) | rem) ^ 0x5412;

    for (int i = 0; i <= 5; ++i) set_mod(q, is_func, 8, i, (bits >> i) & 1, 1);
    set_mod(q, is_func, 8, 7, (bits >> 6) & 1, 1);
    set_mod(q, is_func, 8, 8, (bits >> 7) & 1, 1);
    set_mod(q, is_func, 7, 8, (bits >> 8) & 1, 1);
    for (int i = 9; i < 15; ++i) set_mod(q, is_func, 14 - i, 8, (bits >> i) & 1, 1);

    for (int i = 0; i < 8; ++i) set_mod(q, is_func, q->size - 1 - i, 8, (bits >> i) & 1, 1);
    for (int i = 8; i < 15; ++i) set_mod(q, is_func, 8, q->size - 15 + i, (bits >> i) & 1, 1);
    set_mod(q, is_func, 8, q->size - 8, 1, 1); /* dark module */
}

static int mask_bit(int mask, int x, int y)
{
    switch (mask) {
    case 0: return ((x + y) % 2) == 0;
    case 1: return (y % 2) == 0;
    case 2: return (x % 3) == 0;
    case 3: return ((x + y) % 3) == 0;
    case 4: return ((y / 2 + x / 3) % 2) == 0;
    case 5: return ((x * y) % 2 + (x * y) % 3) == 0;
    case 6: return (((x * y) % 2 + (x * y) % 3) % 2) == 0;
    default: return (((x + y) % 2 + (x * y) % 3) % 2) == 0;
    }
}

bool qr_encode_bytes(const uint8_t *data, size_t len, qr_code_t *out)
{
    if (!data || !out || len > 106) return false;
    const qr_spec_t *sp = NULL;
    for (int i = 0; i < 5; ++i) {
        if (len + 2 <= QR_SPECS[i].data_cw) { sp = &QR_SPECS[i]; break; }
    }
    if (!sp) return false;

    memset(out, 0, sizeof *out);
    out->size = sp->size;

    uint8_t cw[134];
    memset(cw, 0, sizeof cw);
    /* Bit stream: mode 0100 (4 bits) + len (8 bits) + data bytes + terminator 0000 */
    uint8_t bits[108 * 8];
    memset(bits, 0, sizeof bits);
    size_t bp = 0;
    bits[bp++] = 0; bits[bp++] = 1; bits[bp++] = 0; bits[bp++] = 0;
    for (int i = 7; i >= 0; --i) bits[bp++] = (uint8_t)((len >> i) & 1u);
    for (size_t b = 0; b < len; ++b)
        for (int i = 7; i >= 0; --i) bits[bp++] = (uint8_t)((data[b] >> i) & 1u);
    for (int i = 0; i < 4 && bp < (size_t)sp->data_cw * 8; ++i) bits[bp++] = 0;
    while (bp % 8 != 0) bits[bp++] = 0;

    size_t bytes_used = bp / 8;
    for (size_t i = 0; i < bytes_used; ++i) {
        uint8_t v = 0;
        for (int j = 0; j < 8; ++j) v = (uint8_t)((v << 1) | bits[i * 8 + j]);
        cw[i] = v;
    }
    const uint8_t pad[2] = {0xEC, 0x11};
    for (size_t i = bytes_used; i < sp->data_cw; ++i) {
        cw[i] = pad[(i - bytes_used) & 1u];
    }

    uint8_t gen[26];
    rs_compute_divisor(sp->ec_cw, gen);
    rs_remainder(cw, sp->data_cw, gen, sp->ec_cw, cw + sp->data_cw);

    size_t total_cw = (size_t)sp->data_cw + sp->ec_cw;
    uint8_t is_func[QR_MAX_SIZE * QR_MAX_SIZE];
    memset(is_func, 0, sizeof is_func);

    /* Timing patterns */
    for (int i = 0; i < sp->size; ++i) {
        set_mod(out, is_func, 6, i, (i % 2) == 0, 1);
        set_mod(out, is_func, i, 6, (i % 2) == 0, 1);
    }
    /* Finders + separators */
    draw_finder(out, is_func, 3, 3);
    draw_finder(out, is_func, sp->size - 4, 3);
    draw_finder(out, is_func, 3, sp->size - 4);
    /* Alignment pattern (Versions 2..5) */
    if (sp->align > 0) draw_align(out, is_func, sp->align, sp->align);
    /* Reserve format info cells */
    draw_format_bits(out, is_func, 0);

    /* Place data + EC bits in zigzag column pairs (right to left) */
    size_t bit_idx = 0;
    size_t total_bits = total_cw * 8;
    for (int right = sp->size - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int vert = 0; vert < sp->size; ++vert) {
            for (int j = 0; j < 2; ++j) {
                int x = right - j;
                int upward = (((right + 1) & 2) == 0);
                int y = upward ? (sp->size - 1 - vert) : vert;
                if (!is_func[y * sp->size + x] && bit_idx < total_bits) {
                    int bit = (cw[bit_idx >> 3] >> (7 - (bit_idx & 7))) & 1;
                    out->modules[y * sp->size + x] = (uint8_t)bit;
                    ++bit_idx;
                }
            }
        }
    }

    /* Apply best simple mask (test masks 0..7 minimizing run-length + dark ratio skew) */
    int best_mask = 0;
    int best_pen = 0x7fffffff;
    uint8_t orig[QR_MAX_SIZE * QR_MAX_SIZE];
    memcpy(orig, out->modules, (size_t)(sp->size * sp->size));
    for (int m = 0; m < 8; ++m) {
        int dark = 0;
        for (int y = 0; y < sp->size; ++y) {
            for (int x = 0; x < sp->size; ++x) {
                int idx = y * sp->size + x;
                uint8_t v = orig[idx];
                if (!is_func[idx] && mask_bit(m, x, y)) v ^= 1;
                out->modules[idx] = v;
                dark += v;
            }
        }
        int pen = 0;
        for (int y = 0; y < sp->size; ++y) {
            int run = 1;
            for (int x = 1; x < sp->size; ++x) {
                if (out->modules[y * sp->size + x] == out->modules[y * sp->size + x - 1]) {
                    if (++run == 5) pen += 3;
                    else if (run > 5) pen += 1;
                } else run = 1;
            }
        }
        for (int x = 0; x < sp->size; ++x) {
            int run = 1;
            for (int y = 1; y < sp->size; ++y) {
                if (out->modules[y * sp->size + x] == out->modules[(y - 1) * sp->size + x]) {
                    if (++run == 5) pen += 3;
                    else if (run > 5) pen += 1;
                } else run = 1;
            }
        }
        int total_m = sp->size * sp->size;
        int pct_diff = (dark * 100 / total_m) - 50;
        if (pct_diff < 0) pct_diff = -pct_diff;
        pen += (pct_diff / 5) * 10;
        if (pen < best_pen) { best_pen = pen; best_mask = m; }
    }

    for (int y = 0; y < sp->size; ++y) {
        for (int x = 0; x < sp->size; ++x) {
            int idx = y * sp->size + x;
            out->modules[idx] = orig[idx];
            if (!is_func[idx] && mask_bit(best_mask, x, y)) out->modules[idx] ^= 1;
        }
    }
    draw_format_bits(out, is_func, best_mask);
    volatile uint8_t *vp;
    vp = cw; for (size_t i = 0; i < sizeof cw; ++i) vp[i] = 0;
    vp = bits; for (size_t i = 0; i < sizeof bits; ++i) vp[i] = 0;
    vp = orig; for (size_t i = 0; i < sizeof orig; ++i) vp[i] = 0;
    return true;
}
