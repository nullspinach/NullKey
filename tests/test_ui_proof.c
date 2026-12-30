#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "qrcode_min.h"
#include "ui_art.h"

static uint32_t hash_frame(const uint16_t *fb)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < SCREEN_W * SCREEN_H; ++i) {
        h ^= fb[i];
        h *= 16777619u;
    }
    return h;
}

static uint32_t render_screen(const nk_ui_t *ui, const char *save_path)
{
    static uint16_t fb[SCREEN_W * SCREEN_H];
    static uint16_t stripe[SCREEN_W * STRIPE_H];
    for (int y = 0; y < SCREEN_H; y += STRIPE_H) {
        ui_paint(ui, y, stripe);
        memcpy(&fb[y * SCREEN_W], stripe, sizeof stripe);
    }
    if (save_path) {
        FILE *f = fopen(save_path, "wb");
        assert(f != NULL);
        fwrite(fb, sizeof(uint16_t), SCREEN_W * SCREEN_H, f);
        fclose(f);
    }
    return hash_frame(fb);
}

int main(void)
{
    /* Test QR encoder V1..V5 */
    qr_code_t qr;
    const char *msg1 = "HELLO";
    assert(qr_encode_bytes((const uint8_t *)msg1, strlen(msg1), &qr) && qr.size == 21);
    const char *msg2 = "otpauth://totp/GitHub:alice?secret=GEZDGNBVGY3TQOJQ&issuer=GitHub";
    assert(qr_encode_bytes((const uint8_t *)msg2, strlen(msg2), &qr) && qr.size == 33);
    /* Dump QR PBM so Python can inspect visually or check finder patterns */
    FILE *pbm = fopen("tests/qr_test.pbm", "w");
    assert(pbm);
    fprintf(pbm, "P1\n%d %d\n", qr.size, qr.size);
    for (int y = 0; y < qr.size; ++y) {
        for (int x = 0; x < qr.size; ++x) fprintf(pbm, "%d ", qr.modules[y * qr.size + x]);
        fprintf(pbm, "\n");
    }
    fclose(pbm);
    /* Overflow rejected cleanly */
    uint8_t too_big[110] = {0};
    assert(!qr_encode_bytes(too_big, sizeof too_big, &qr));

    static vault_data_t v;
    vault_wipe(&v);
    v.count = 2;
    strcpy(v.entries[0].title, "GitHub");
    strcpy(v.entries[0].username, "alice@example.com");
    strcpy(v.entries[0].password, "q9!XmK7#p0O@");
    strcpy(v.entries[0].totp_secret, "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ");
    v.entries[0].flags = ENTRY_FLAG_FAV | ENTRY_FLAG_HAS_TOTP;
    v.entries[0].totp_digits = 6; v.entries[0].totp_period = 30;
    strcpy(v.entries[1].title, "AWS");
    strcpy(v.entries[1].username, "root-prod");
    strcpy(v.entries[1].totp_secret, "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ");
    v.entries[1].totp_digits = 6; v.entries[1].totp_period = 30;

    nk_ui_t ui;
    memset(&ui, 0, sizeof ui);
    ui.sd_ok = true;
    ui.vault_exists = true;
    ui.batt_pct = 84;
    ui.usb_mounted = true;
    ui.clk_src = CLK_USB;
    ui.utc_epoch = 1234567890ULL;
    ui.vault = &v;
    ui.hits[0] = 0; ui.hits[1] = 1; ui.hit_count = 2;
    ui.pose = BUDDY_IDLE;
    ui.lock_rem_sec = 42;
    ui.reveal_rem_sec = 12;
    ui.qr = &qr;
    ui.cadence_ms = 12;
    ui.free_heap = 212000;
    ui.ota_slot = "ota_1";
    strcpy(ui.input_buf, "testpass12");
    strcpy(ui.manual_time, "2026-12-21 03:00");

    /* Verify all 6 lock screen skins produce distinct frames */
    uint32_t skin_h[NK_SKIN_COUNT];
    ui.screen = SCR_LOCK;
    for (int s = 0; s < NK_SKIN_COUNT; ++s) {
        ui.lock_skin = (uint8_t)s;
        skin_h[s] = render_screen(&ui, NULL);
        for (int j = 0; j < s; ++j) assert(skin_h[s] != skin_h[j]);
    }

    /* Verify all 18 screens render cleanly with non-identical hashes */
    uint32_t scr_h[18];
    for (int sc = 0; sc < 18; ++sc) {
        ui.screen = (nk_screen_t)sc;
        ui.boot_ms = 900;
        ui.armed = (sc == SCR_DETAIL) ? ARM_PASS : ARM_NONE;
        ui.qr_mode = (sc == SCR_REVEAL_QR);
        ui.ble_pairing = (sc == SCR_TRANSPORT);
        ui.ble_passkey = 739402;
        ui.portal_active = (sc == SCR_BLE_PORTAL);
        ui.portal_sub = (sc == SCR_BLE_PORTAL);
        strcpy(ui.portal_pin, "482910");
        ui.portal_rem_sec = 545;
        ui.setup_step = (sc == SCR_SETUP) ? 1 : 0;
        ui.guide_page = 0;
        ui.home_sel = 0;
        ui.totp_vault = &v;
        ui.lock_skin = 0;
        scr_h[sc] = render_screen(&ui, NULL);
        for (int j = 0; j < sc; ++j) assert(scr_h[sc] != scr_h[j]);
    }

    printf("PASS test_ui_proof (6 distinct lock skins + 18 distinct screens + QR V1/V4)\n");
    return 0;
}
