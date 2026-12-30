#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include <unistd.h>
#include "board.h"
#include "bootloader_random.h"
#include "buddy.h"
#include "clock_sync.h"
#include "crypto_vault.h"
#include "driver/usb_serial_jtag.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hid_ble.h"
#include "hid_layouts.h"
#include "hid_usb.h"
#include "ns_keymap.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "qrcode_min.h"
#include "sound_fx.h"
#include "totp.h"
#include "ui_art.h"
#include "ble_portal.h"
#include "portal_core.h"

#define VAULT_PATH     "/sd/NULLKEY.VLT"
#define VAULT_BAK      "/sd/NULLKEY.BAK"

static nk_ui_t ui;
static vault_data_t s_main_vault;
static char s_session_master[96];
static bool s_main_unlocked;
static bool s_editing_text;
static qr_code_t s_qr;
static nvs_handle_t s_nvs;
static uint16_t s_stripe[SCREEN_W * STRIPE_H] __attribute__((aligned(4)));

static int64_t s_boot_us;
static int64_t s_last_input_us;
static int64_t s_notice_until_us;
static int64_t s_reveal_until_us;
static int64_t s_esc_down_us;
static volatile bool s_force_lock;
static bool s_ble_portal_pending;
static uint32_t s_kdf_iters = NSK2_DEFAULT_ITERS;
static uint64_t s_last_saved_epoch;
static uint64_t s_last_vault_seq;
static uint64_t s_clk_sync_us;
static uint64_t s_clk_base_utc;
static char s_setup_master_tmp[96];
static char s_quick_pin[8];
static int64_t s_pin_lock_us;

static const uint32_t KDF_OPTIONS[3] = { 50000u, 100000u, 150000u };

static void clear_ui_ble(void)
{
    ui.ble_connected = false;
    ui.ble_encrypted = false;
    ui.ble_authenticated = false;
    ui.ble_subscribed = false;
    ui.ble_pairing = false;
    ui.ble_passkey = 0;
    ui.ble_last_rc = 0;
    ui.ble_name[0] = '\0';
    for (int i = 0; i < 3; ++i) ui.ble_slot_bonded[i] = false;
}

static void toast(const char *msg)
{
    snprintf(ui.notice, sizeof ui.notice, "%.39s", msg ? msg : "");
    s_notice_until_us = esp_timer_get_time() + 1900000LL;
}

static void paint_frame_now(void)
{
    for (int y = 0; y < SCREEN_H; y += STRIPE_H) {
        ui_paint(&ui, y, s_stripe);
        (void)display_stripe(y, s_stripe);
    }
}

static bool is_usb_power_connected(void)
{
    return (ui.transport == XPORT_USB) ? hid_usb_active() : usb_serial_jtag_is_connected();
}

static void save_prefs(void)
{
    if (!s_nvs) return;
    uint32_t p = (uint32_t)(ui.theme & 0x7Fu) |
                 ((uint32_t)(ui.lock_skin & 0x07u) << 7) |
                 ((uint32_t)(ui.layout & 0x07u) << 10) |
                 ((uint32_t)(ui.cadence_ms & 0x3Fu) << 13) |
                 ((uint32_t)(ui.sound_on ? 1u : 0u) << 19) |
                 ((uint32_t)(ui.hide_pass_len ? 1u : 0u) << 20) |
                 ((uint32_t)(ui.reduced_motion ? 1u : 0u) << 21) |
                 ((uint32_t)(ui.usb_pure_hid ? 1u : 0u) << 22) |
                 ((uint32_t)(ui.lock_timeout_sec) << 24);
    (void)nvs_set_u32(s_nvs, "prefs", p);
    (void)nvs_set_u8(s_nvs, "fails", ui.fail_count);
    (void)nvs_set_u8(s_nvs, "bslot", ui.ble_slot);
    (void)nvs_set_u8(s_nvs, "pble", ui.prefer_ble_boot ? 1 : 0);
    (void)nvs_set_u8(s_nvs, "scrto", ui.screen_timeout_sec);
    (void)nvs_commit(s_nvs);
}

static void load_prefs(void)
{
    ui.theme = 0;
    ui.lock_skin = 0;
    ui.layout = LAYOUT_US;
    ui.cadence_ms = 12;
    ui.lock_timeout_sec = 60;
    ui.screen_timeout_sec = 60;
    ui.sound_on = true;
    ui.hide_pass_len = false;
    ui.reduced_motion = false;
    ui.prefer_ble_boot = true;
    if (!s_nvs) return;
    uint32_t p = 0;
    if (nvs_get_u32(s_nvs, "prefs", &p) == ESP_OK) {
        ui.theme = (uint8_t)((p & 0x7Fu) % NK_PALETTE_COUNT);
        ui.lock_skin = (uint8_t)(((p >> 7) & 0x07u) % NK_SKIN_COUNT);
        ui.layout = (uint8_t)(((p >> 10) & 0x07u) % LAYOUT_COUNT);
        uint8_t cad = (uint8_t)((p >> 13) & 0x3Fu);
        if (cad == 5 || cad == 12 || cad == 25 || cad == 40) ui.cadence_ms = cad;
        ui.sound_on = ((p >> 19) & 1u) != 0;
        ui.hide_pass_len = ((p >> 20) & 1u) != 0;
        ui.reduced_motion = ((p >> 21) & 1u) != 0;
        ui.usb_pure_hid = ((p >> 22) & 1u) != 0;
        uint8_t to = (uint8_t)((p >> 24) & 0xFFu);
        if (to >= 15) ui.lock_timeout_sec = to;
    }
    uint8_t fails = 0, bslot = 0, pble = 1, scrto = 60;
    if (nvs_get_u8(s_nvs, "fails", &fails) == ESP_OK) ui.fail_count = fails;
    if (nvs_get_u8(s_nvs, "bslot", &bslot) == ESP_OK) ui.ble_slot = (uint8_t)(bslot % 3);
    if (nvs_get_u8(s_nvs, "pble", &pble) == ESP_OK) ui.prefer_ble_boot = (pble != 0);
    if (nvs_get_u8(s_nvs, "scrto", &scrto) == ESP_OK &&
        (scrto == 0 || scrto == 15 || scrto == 30 || scrto == 60 || scrto == 120)) {
        ui.screen_timeout_sec = scrto;
    }
    (void)nvs_get_u64(s_nvs, "last_seq", &s_last_vault_seq);
    (void)nvs_get_u64(s_nvs, "last_utc", &s_last_saved_epoch);
    sound_fx_set_enabled(ui.sound_on);
}

static void record_epoch(uint64_t utc, nk_clk_src_t src)
{
    if (s_last_saved_epoch > 0 && utc + 3600ULL < s_last_saved_epoch) {
        ui.clock_rollback_warn = true;
    } else {
        ui.clock_rollback_warn = false;
    }
    s_clk_base_utc = utc;
    s_clk_sync_us = (uint64_t)esp_timer_get_time();
    ui.utc_epoch = utc;
    ui.clk_src = src;
    if (s_nvs && utc > s_last_saved_epoch) {
        s_last_saved_epoch = utc;
        (void)nvs_set_u64(s_nvs, "last_utc", utc);
        (void)nvs_commit(s_nvs);
    }
    clock_format_utc(utc, ui.manual_time, sizeof ui.manual_time);
}

static uint64_t current_utc(void)
{
    if (ui.clk_src == CLK_UNSET) return 0;
    int64_t elapsed_us = esp_timer_get_time() - (int64_t)s_clk_sync_us;
    uint64_t elapsed_s = elapsed_us > 0 ? (uint64_t)(elapsed_us / 1000000LL) : 0ULL;
    return s_clk_base_utc + elapsed_s;
}

static uint64_t adjusted_utc(void)
{
    int64_t t = (int64_t)current_utc() + (int64_t)ui.clk_nudge_sec;
    return t > 0 ? (uint64_t)t : 0ULL;
}

static const vault_entry_t *get_entry_at(int idx)
{
    if (idx < 0 || idx >= s_main_vault.count) return NULL;
    return &s_main_vault.entries[idx];
}

static int collect_totp_idxs(int *out, int cap)
{
    int n = 0;
    for (int i = 0; i < s_main_vault.count && n < cap; ++i) {
        if (s_main_vault.entries[i].totp_secret[0]) out[n++] = i;
    }
    return n;
}

static int collect_acct_idxs(int *out, int cap)
{
    int n = 0;
    for (int i = 0; i < s_main_vault.count && n < cap; ++i) {
        if (s_main_vault.entries[i].type != ENTRY_TOTP_ONLY) out[n++] = i;
    }
    return n;
}

static const vault_entry_t *find_linked_totp(const char *acct_title)
{
    int idx = portal_find_linked_totp_idx(&s_main_vault, acct_title);
    return idx >= 0 ? &s_main_vault.entries[idx] : NULL;
}

static void set_note_link(char *note, size_t cap, const char *acct_title)
{
    portal_set_note_link(note, cap, acct_title);
}

static void rebuild_view(void)
{
    ui.vault = s_main_unlocked ? &s_main_vault : NULL;
    ui.totp_vault = NULL;
    ui.totp_vault_exists = false;
}

static bool ci_contains(const char *hay, const char *needle)
{
    if (!needle || !*needle) return true;
    if (!hay) return false;
    size_t nl = strlen(needle);
    for (size_t i = 0; hay[i]; ++i) {
        size_t j = 0;
        while (j < nl && hay[i + j] &&
               tolower((unsigned char)hay[i + j]) == tolower((unsigned char)needle[j])) {
            ++j;
        }
        if (j == nl) return true;
    }
    return false;
}

static void refilter(void)
{
    ui.hit_count = 0;
    for (int i = 0; i < s_main_vault.count && ui.hit_count < (int)VAULT_MAX_ENTRIES; ++i) {
        const vault_entry_t *e = &s_main_vault.entries[i];
        if (e->type == ENTRY_TOTP_ONLY) continue;
        if (ui.cat_filter == 1 && e->type != ENTRY_LOGIN) continue;
        if (ui.cat_filter == 2 && !(e->flags & ENTRY_FLAG_FAV)) continue;
        if (ui.cat_filter == 3 && e->type != ENTRY_NOTE) continue;
        if (!ci_contains(e->title, ui.query) && !ci_contains(e->username, ui.query)) continue;
        ui.hits[ui.hit_count++] = i;
    }
    if (ui.sel >= ui.hit_count) ui.sel = ui.hit_count > 0 ? ui.hit_count - 1 : 0;
}

static void on_portal_clock(uint64_t utc)
{
    record_epoch(utc, CLK_BLE);
    (void)clock_rtc_save(utc);
    toast("BLE CLOCK SYNCED");
}

static bool save_active_vault(void);
static void switch_transport(nk_transport_t target);

static void exit_ble_portal(void)
{
    bool saved = true;
    if (ui.portal_active) {
        ble_portal_stop();
        ui.portal_active = false;
    }
    if (ble_portal_take_dirty() && s_main_unlocked) {
        saved = save_active_vault();
    }
    rebuild_view();
    refilter();
    if (s_main_unlocked) ui.screen = SCR_HOME;
    else ui.screen = SCR_LOCK;
    toast(saved ? "BLE PORTAL CLOSED" : "SAVE ERR ON EXIT");
}

static void on_ble_portal_stop(void)
{
    ui.portal_active = false;
    if (ble_portal_take_dirty() && s_main_unlocked) {
        (void)save_active_vault();
    }
    rebuild_view();
    refilter();
    if (s_main_unlocked) ui.screen = SCR_HOME;
    else ui.screen = SCR_LOCK;
    toast("BLE PORTAL CLOSED");
}

static void enter_ble_portal(void)
{
    if (!s_main_unlocked) {
        s_ble_portal_pending = true;
        toast("UNLOCK -> BLE PORTAL");
        return;
    }
    if (ui.transport != XPORT_BLE) {
        switch_transport(XPORT_BLE);
        if (ui.transport != XPORT_BLE) return;
    }
    if (ble_portal_start(&s_main_vault, save_active_vault, on_portal_clock, on_ble_portal_stop)) {
        ui.portal_active = true;
        ui.screen = SCR_BLE_PORTAL;
        sound_fx_play(SFX_PAIR);
        toast("OPEN BLUEFY / CHROME");
    } else {
        sound_fx_play(SFX_WARN);
        toast("BLE SYNC FAILED");
    }
}

static void toggle_ble_portal(void)
{
    if (ui.pin_lock_active || ui.backoff_ms > 0) return;
    if (ui.portal_active) exit_ble_portal();
    else enter_ble_portal();
}

static void lock_and_wipe(const char *reason)
{
    if (ui.portal_active) {
        ble_portal_stop();
        ui.portal_active = false;
        if (ble_portal_take_dirty() && s_main_unlocked) {
            (void)save_active_vault();
        }
    }
    s_ble_portal_pending = false;
    vault_wipe(&s_main_vault);
    ns_memzero(s_session_master, sizeof s_session_master);
    ns_memzero(s_setup_master_tmp, sizeof s_setup_master_tmp);
    ns_memzero(s_quick_pin, sizeof s_quick_pin);
    ui.pin_lock_active = false;
    ui.has_quick_pin = false;
    ui.pin_fails = 0;
    s_pin_lock_us = 0;
    ns_memzero(ui.input_buf, sizeof ui.input_buf);
    ns_memzero(&ui.draft, sizeof ui.draft);
    ns_memzero(&s_qr, sizeof s_qr);
    s_main_unlocked = false;
    ui.vault = NULL;
    ui.totp_vault = NULL;
    ui.armed = ARM_NONE;
    ui.typing_active = false;
    ui.peek_pass = false;
    ui.unlocking_totp_vault = false;
    ui.rollback_warn = false;
    ui.del_confirm = false;
    ui.forget_confirm = false;
    ui.screen = SCR_LOCK;
    ui.pose = BUDDY_SLEEPING;
    ui.pose_ms = 0;
    s_force_lock = false;
    sound_fx_play(SFX_LOCK);
    if (reason) toast(reason);
}

static void on_usb_unmount(void)
{
    if (ui.transport == XPORT_USB && s_main_unlocked) s_force_lock = true;
}

static void on_ble_disc(void)
{
    if (ui.transport == XPORT_BLE && s_main_unlocked) s_force_lock = true;
}

static void switch_transport(nk_transport_t target)
{
    if (target == ui.transport) return;
    if (ui.portal_active) {
        ble_portal_stop();
        ui.portal_active = false;
        if (ble_portal_take_dirty() && s_main_unlocked) (void)save_active_vault();
    }
    nk_transport_t prev = ui.transport;
    ui.transport = target;
    ui.forget_confirm = false;
    if (prev == XPORT_BLE) {
        clear_ui_ble();
        hid_ble_stop();
    }
    if (prev == XPORT_USB) {
        hid_usb_disconnect();
    }
    if (target == XPORT_USB) {
        if (hid_usb_init(ui.usb_pure_hid ? USB_MODE_PURE_HID : USB_MODE_HID_SYNC, on_usb_unmount)) {
            toast(ui.usb_pure_hid ? "USB PURE HID ACTIVE" : "USB HID+SYNC ACTIVE");
        } else {
            ui.transport = XPORT_AIRGAP;
            sound_fx_play(SFX_WARN);
            toast("USB START FAILED");
        }
    } else if (target == XPORT_BLE) {
        if (hid_ble_start(ui.ble_slot, on_ble_disc)) {
            sound_fx_play(SFX_PAIR);
            toast("BLE HID PAIRING (120S)");
        } else {
            ui.transport = XPORT_AIRGAP;
            clear_ui_ble();
            sound_fx_play(SFX_WARN);
            toast("BLE START FAILED");
        }
    } else {
        toast("AIR-GAP (RADIOS OFF)");
    }
}

static void typing_progress(uint8_t pct)
{
    ui.typing_pct = pct;
    for (int y = 0; y < SCREEN_H; y += STRIPE_H) {
        ui_paint(&ui, y, s_stripe);
        (void)display_stripe(y, s_stripe);
    }
}

static void execute_armed_type(void)
{
    const vault_entry_t *e = get_entry_at(ui.detail_idx);
    if (!e) return;
    if (ui.transport == XPORT_AIRGAP) { toast("AIR-GAP: USE [V] OR [Q]"); ui.armed = ARM_NONE; return; }
    hid_layout_t lay = (e->layout_ovr > 0 && e->layout_ovr <= LAYOUT_COUNT)
                           ? (hid_layout_t)(e->layout_ovr - 1) : (hid_layout_t)ui.layout;
    uint8_t cad = e->cadence_ovr ? (uint8_t[]){0,5,12,25,40}[e->cadence_ovr % 5] : ui.cadence_ms;

    char payload[256];
    ns_memzero(payload, sizeof payload);
    if (ui.armed == ARM_USER) {
        snprintf(payload, sizeof payload, "%s", e->username);
    } else if (ui.armed == ARM_PASS) {
        snprintf(payload, sizeof payload, "%s", e->password);
    } else if (ui.armed == ARM_FULL) {
        snprintf(payload, sizeof payload, "%s\t%s\n", e->username, e->password);
    } else if (ui.armed == ARM_NOTE) {
        snprintf(payload, sizeof payload, "%s", e->note);
    } else if (ui.armed == ARM_TOTP) {
        if (ui.clk_src == CLK_UNSET) { toast("CLOCK UNSET"); ui.armed = ARM_NONE; return; }
        const vault_entry_t *te = (ui.detail_is_totp || e->totp_secret[0]) ? e : find_linked_totp(e->title);
        if (!te || !te->totp_secret[0]) { toast("NO 2FA LINKED"); ui.armed = ARM_NONE; return; }
        uint8_t period = te->totp_period ? te->totp_period : 30;
        uint8_t rem = 0;
        char code[16] = {0};
        if (!totp_generate(te->totp_secret, adjusted_utc(), (totp_alg_t)te->totp_alg,
                           te->totp_digits ? te->totp_digits : 6, period, code, sizeof code, &rem)) {
            toast("BAD TOTP SECRET");
            ui.armed = ARM_NONE;
            return;
        }
        /* <2s boundary guard: wait cleanly for next fresh window while honoring disconnect */
        if (rem <= 2) {
            ui.waiting_fresh_totp = true;
            for (int y = 0; y < SCREEN_H; y += STRIPE_H) { ui_paint(&ui, y, s_stripe); (void)display_stripe(y, s_stripe); }
            uint32_t wait_ms = (uint32_t)(rem + 1) * 1000u;
            for (uint32_t w = 0; w < wait_ms; w += 100u) {
                if (s_force_lock) { ui.waiting_fresh_totp = false; ui.armed = ARM_NONE; return; }
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            ui.waiting_fresh_totp = false;
            if (!totp_generate(te->totp_secret, adjusted_utc(), (totp_alg_t)te->totp_alg,
                               te->totp_digits ? te->totp_digits : 6, period, code, sizeof code, &rem)) {
                toast("BAD TOTP SECRET");
                ui.armed = ARM_NONE;
                return;
            }
        }
        snprintf(payload, sizeof payload, "%s", code);
        ns_memzero(code, sizeof code);
    }

    char bad = 0;
    if (!hid_layout_validate(lay, payload, &bad)) {
        char m[36];
        snprintf(m, sizeof m, "BAD CHAR '%c' FOR %s", (bad >= 32 && bad <= 126) ? bad : '?', hid_layout_name(lay));
        ns_memzero(payload, sizeof payload);
        toast(m);
        sound_fx_play(SFX_WARN);
        ui.armed = ARM_NONE;
        return;
    }

    ui.typing_active = true;
    ui.typing_pct = 0;
    bool ok = (ui.transport == XPORT_USB) ? hid_usb_type_text(payload, lay, cad, typing_progress)
                                          : hid_ble_type_text(payload, lay, cad, typing_progress);
    ns_memzero(payload, sizeof payload);
    ui.typing_active = false;
    ui.armed = ARM_NONE;
    if (ok) {
        sound_fx_play(SFX_UNLOCK);
        toast("TYPED OK");
    } else {
        sound_fx_play(SFX_WARN);
        if (ui.transport == XPORT_USB) {
            toast("USB NOT READY");
        } else {
            ble_hid_status_t bs;
            hid_ble_get_status(&bs);
            if (!bs.connected) toast("BT NOT CONNECTED");
            else if (!bs.encrypted || !bs.authenticated || !bs.bonded) toast("BT NOT PAIRED (MITM)");
            else if (!bs.subscribed) toast("BT WAIT (NO SUB)");
            else {
                char tm[32];
                snprintf(tm, sizeof tm, "BT TX ERR (%d)", bs.last_rc);
                toast(tm);
            }
        }
    }
}

static const char *err_name(vault_err_t e)
{
    switch (e) {
    case VLT_ERR_IO: return "IO";
    case VLT_ERR_MISSING: return "MISS";
    case VLT_ERR_FORMAT: return "FMT";
    case VLT_ERR_AUTH: return "AUTH";
    case VLT_ERR_OVERFLOW: return "MEM";
    case VLT_ERR_PARAM: return "ARG";
    default: return "ERR";
    }
}

static bool save_active_vault(void)
{
    int mv = board_battery_mv();
    if (board_battery_state(is_usb_power_connected()) == BATT_DISCHARGING && mv > 0 && mv < 3250) {
        toast("BATT CRITICAL: PLUG USB");
        sound_fx_play(SFX_WARN);
        return false;
    }
    uint64_t prev_seq = s_main_vault.vault_seq;
    s_main_vault.vault_seq++;
    vault_err_t err = nsk2_save_file(VAULT_PATH, VAULT_BAK, &s_main_vault,
                                     s_session_master, NULL, s_kdf_iters, 0);
    if (err != VLT_OK) {
        s_main_vault.vault_seq = prev_seq;
        char m[32];
        snprintf(m, sizeof m, "SAVE FAIL: %s", err_name(err));
        toast(m);
        sound_fx_play(SFX_DENIED);
        return false;
    }
    ui.bak_exists = nsk2_file_exists(VAULT_BAK);
    if (s_nvs && s_main_vault.vault_seq > s_last_vault_seq) {
        s_last_vault_seq = s_main_vault.vault_seq;
        (void)nvs_set_u64(s_nvs, "last_seq", s_last_vault_seq);
        (void)nvs_commit(s_nvs);
    }
    rebuild_view();
    refilter();
    return true;
}

static void handle_cdc(void)
{
    char line[96];
    if (!hid_usb_cdc_poll_line(line, sizeof line)) return;

    /* STRICT NON-SECRET WHITELIST: no plaintext reads, no remote unlock, no remote typing */
    if (strcmp(line, "STATUS") == 0) {
        char resp[160];
        snprintf(resp, sizeof resp, "NULLKEY v1 slot=%s sd=%d locked=%d clk=%s heap=%u batt=%d mv=%d n=%u bak=%d\n",
                 ui.ota_slot ? ui.ota_slot : "?", ui.sd_ok, !s_main_unlocked,
                 nk_clk_name(ui.clk_src), (unsigned)esp_get_free_heap_size(), ui.batt_pct,
                 board_battery_mv(), (unsigned)s_main_vault.count, ui.bak_exists);
        hid_usb_cdc_write(resp);
    } else if (strncmp(line, "TIME ", 5) == 0) {
        if (s_main_unlocked || ui.screen == SCR_CLOCK_SYNC) {
            uint64_t utc = strtoull(line + 5, NULL, 10);
            if (utc >= 1767225600ULL && utc < 4102444800ULL) { /* >= 2026-01-01 */
                record_epoch(utc, CLK_USB);
                (void)clock_rtc_save(utc);
                toast("USB CLOCK SYNCED");
                hid_usb_cdc_write("OK TIME\n");
            } else {
                hid_usb_cdc_write("ERR RANGE\n");
            }
        } else {
            hid_usb_cdc_write("ERR LOCKED\n");
        }
    } else if (strcmp(line, "GET_VAULT_ENC") == 0) {
        if (!ui.sd_ok || !nsk2_file_exists(VAULT_PATH)) {
            hid_usb_cdc_write("ERR NO_VAULT\n");
        } else {
            FILE *f = fopen(VAULT_PATH, "rb");
            long sz = -1;
            if (f) {
                fseek(f, 0, SEEK_END);
                sz = ftell(f);
                fseek(f, 0, SEEK_SET);
            }
            if (!f || sz <= 0) {
                if (f) fclose(f);
                hid_usb_cdc_write("ERR IO\n");
            } else {
                char hdr[32];
                snprintf(hdr, sizeof hdr, "BLOB %ld\n", sz);
                hid_usb_cdc_write(hdr);
                uint8_t chunk[256];
                size_t rd;
                while ((rd = fread(chunk, 1, sizeof chunk, f)) > 0) {
                    hid_usb_cdc_write_raw(chunk, rd);
                }
                fclose(f);
            }
        }
    } else if (strncmp(line, "PUT_VAULT_ENC ", 14) == 0) {
        char *endp = NULL;
        long sz = strtol(line + 14, &endp, 10);
        int mv = board_battery_mv();
        if (s_main_unlocked) {
            hid_usb_cdc_write("ERR LOCK FIRST\n");
        } else if (!endp || *endp != '\0' || !ui.sd_ok || sz < 4096 || sz > 131072) {
            hid_usb_cdc_write("ERR SIZE\n");
        } else if (board_battery_state(hid_usb_active()) == BATT_DISCHARGING && mv > 0 && mv < 3250) {
            hid_usb_cdc_write("ERR BATT\n");
        } else {
            static const char *TMP_PATH = "/sd/NK_SAVE.TMP";
            FILE *f = fopen(TMP_PATH, "wb");
            if (!f) {
                hid_usb_cdc_write("ERR IO\n");
            } else {
                hid_usb_cdc_write("READY\n");
                uint8_t hdr[NSK2_HDR_SIZE];
                int got_h = hid_usb_cdc_read_raw(hdr, sizeof hdr, 5000);
                uint16_t ver = (got_h == (int)sizeof hdr) ? (uint16_t)(hdr[4] | (hdr[5] << 8)) : 0;
                uint8_t kdf_id = (got_h == (int)sizeof hdr) ? hdr[8] : 0;
                uint8_t slots = (got_h == (int)sizeof hdr) ? hdr[9] : 0;
                uint16_t rsv = (got_h == (int)sizeof hdr) ? (uint16_t)(hdr[10] | (hdr[11] << 8)) : 1;
                uint32_t iters = (got_h == (int)sizeof hdr)
                    ? ((uint32_t)hdr[12] | ((uint32_t)hdr[13] << 8) | ((uint32_t)hdr[14] << 16) | ((uint32_t)hdr[15] << 24)) : 0;
                uint32_t bsz = (got_h == (int)sizeof hdr)
                    ? ((uint32_t)hdr[16] | ((uint32_t)hdr[17] << 8) | ((uint32_t)hdr[18] << 16) | ((uint32_t)hdr[19] << 24)) : 0;
                uint32_t plen = (got_h == (int)sizeof hdr)
                    ? ((uint32_t)hdr[32] | ((uint32_t)hdr[33] << 8) | ((uint32_t)hdr[34] << 16) | ((uint32_t)hdr[35] << 24)) : 0;
                size_t slots_b = (size_t)slots * NSK2_SLOT_SIZE;
                bool hdr_ok = (got_h == (int)sizeof hdr) && memcmp(hdr, "NSK2", 4) == 0 &&
                              ver == 2 && kdf_id == 1 && rsv == 0 &&
                              slots >= 1 && slots <= NSK2_MAX_SLOTS &&
                              iters >= NSK2_MIN_ITERS && iters <= NSK2_MAX_ITERS &&
                              bsz == (uint32_t)sz &&
                              (NSK2_HDR_SIZE + slots_b + NSK2_TAG_SIZE <= (size_t)sz) &&
                              (plen <= (size_t)sz - NSK2_HDR_SIZE - slots_b - NSK2_TAG_SIZE);
                bool ok = hdr_ok && (fwrite(hdr, 1, sizeof hdr, f) == sizeof hdr);
                size_t rem = ok ? ((size_t)sz - sizeof hdr) : 0;
                uint8_t chunk[256];
                while (ok && rem > 0) {
                    size_t take = rem > sizeof chunk ? sizeof chunk : rem;
                    int got = hid_usb_cdc_read_raw(chunk, take, 5000);
                    if (got != (int)take || fwrite(chunk, 1, take, f) != take) { ok = false; break; }
                    rem -= take;
                }
                ns_memzero(chunk, sizeof chunk);
                if (ok) { fflush(f); (void)fsync(fileno(f)); }
                if (fclose(f) != 0) ok = false;
                if (!ok) {
                    (void)remove(TMP_PATH);
                    hid_usb_cdc_write(hdr_ok ? "ERR IO\n" : "ERR FORMAT\n");
                } else {
                    bool had_orig = nsk2_file_exists(VAULT_PATH);
                    bool moved_bak = false;
                    if (had_orig) {
                        (void)remove(VAULT_BAK);
                        moved_bak = (rename(VAULT_PATH, VAULT_BAK) == 0);
                    } else {
                        (void)remove(VAULT_PATH);
                    }
                    if ((!had_orig || moved_bak) && rename(TMP_PATH, VAULT_PATH) == 0) {
                        ui.vault_exists = true;
                        ui.vault_corrupt = false;
                        ui.bak_exists = nsk2_file_exists(VAULT_BAK);
                        hid_usb_cdc_write("OK SAVED\n");
                        toast("VAULT UPDATED VIA USB");
                    } else {
                        if (moved_bak) (void)rename(VAULT_BAK, VAULT_PATH);
                        (void)remove(TMP_PATH);
                        hid_usb_cdc_write("ERR IO\n");
                    }
                }
            }
        }
    } else if (strcmp(line, "OLD_FIRMWARE") == 0) {
        if (!s_main_unlocked) {
            const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
            if (p && esp_ota_set_boot_partition(p) == ESP_OK) {
                hid_usb_cdc_write("OK REBOOTING OTA_0\n");
                vTaskDelay(pdMS_TO_TICKS(120));
                esp_restart();
            } else {
                hid_usb_cdc_write("ERR NO_OTA0\n");
            }
        } else {
            hid_usb_cdc_write("ERR LOCK FIRST\n");
        }
    } else {
        hid_usb_cdc_write("ERR UNKNOWN\n");
    }
    ns_memzero(line, sizeof line);
}

static void text_append(char *dst, size_t cap, char ch)
{
    size_t len = strlen(dst);
    if (ch == NS_KEY_BS) {
        if (len > 0) dst[len - 1] = '\0';
    } else if (ch >= 32 && ch <= 126 && len + 1 < cap) {
        dst[len] = ch;
        dst[len + 1] = '\0';
    }
}

static void try_unlock(void)
{
    if (!ui.sd_ok || ui.backoff_ms > 0) return;
    if (!ui.input_buf[0]) return;

    /* Paint live verifying overlay so PBKDF2 never looks frozen */
    ui.verifying = true;
    for (int y = 0; y < SCREEN_H; y += STRIPE_H) {
        ui_paint(&ui, y, s_stripe);
        (void)display_stripe(y, s_stripe);
    }
    int64_t t0 = esp_timer_get_time();
    uint16_t hflags = 0; uint32_t iters = 0;
    vault_err_t err = nsk2_load_file(VAULT_PATH, ui.input_buf, &s_main_vault, &hflags, &iters);
    uint32_t elapsed_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000LL);
    ui.verifying = false;

    if (err == VLT_OK) {
        ui.fail_count = 0;
        save_prefs();
        strncpy(s_session_master, ui.input_buf, sizeof s_session_master - 1);
        s_main_unlocked = true;
        s_kdf_iters = iters;
        if (s_main_vault.vault_seq < s_last_vault_seq) ui.rollback_warn = true;
        else if (s_nvs) {
            s_last_vault_seq = s_main_vault.vault_seq;
            (void)nvs_set_u64(s_nvs, "last_seq", s_last_vault_seq);
            (void)nvs_commit(s_nvs);
        }
        ns_memzero(ui.input_buf, sizeof ui.input_buf);
        ui.peek_pass = false;
        rebuild_view();
        refilter();
        ui.screen = SCR_HOME;
        ui.pose = BUDDY_SUCCESS;
        ui.pose_ms = 0;
        if (s_ble_portal_pending) {
            s_ble_portal_pending = false;
            enter_ble_portal();
        } else {
            sound_fx_play(SFX_UNLOCK);
            char um[40];
            snprintf(um, sizeof um, "UNLOCKED (%.1fS)", (float)elapsed_ms / 1000.0f);
            toast(ui.rollback_warn ? "WARN: OLD VAULT COPY" : um);
        }
    } else if (err == VLT_ERR_FORMAT) {
        ns_memzero(ui.input_buf, sizeof ui.input_buf);
        ui.vault_corrupt = true;
        ui.bak_exists = nsk2_file_exists(VAULT_BAK);
        sound_fx_play(SFX_WARN);
    } else if (err == VLT_ERR_IO || err == VLT_ERR_MISSING || err == VLT_ERR_OVERFLOW) {
        ns_memzero(ui.input_buf, sizeof ui.input_buf);
        ui.peek_pass = false;
        char em[32];
        snprintf(em, sizeof em, "LOAD ERR: %s", err_name(err));
        toast(em);
        sound_fx_play(SFX_WARN);
    } else {
        ns_memzero(ui.input_buf, sizeof ui.input_buf);
        ui.peek_pass = false;
        if (ui.fail_count < 10) ++ui.fail_count;
        static const uint32_t BACKOFF_MS[6] = { 1000, 2000, 5000, 15000, 30000, 60000 };
        int bi = ui.fail_count - 1;
        if (bi > 5) bi = 5;
        ui.backoff_ms = BACKOFF_MS[bi];
        ui.backoff_total_ms = ui.backoff_ms;
        save_prefs();
        sound_fx_play(SFX_DENIED);
    }
}

static void handle_key(const key_event_t *ev)
{
    s_last_input_us = esp_timer_get_time();
    /* Always clear ESC hold & peek state on release, even while screen is blacked out */
    if (!ev->pressed && ev->ch == NS_KEY_ESC) s_esc_down_us = 0;
    if (!ev->pressed && (ev->ch == 'v' || ev->ch == 'V' || ev->ch == NS_KEY_FN)) ui.peek_pass = false;

    if (display_is_blackout()) {
        if (ev->pressed) {
            for (int y = 0; y < SCREEN_H; y += STRIPE_H) { ui_paint(&ui, y, s_stripe); (void)display_stripe(y, s_stripe); }
        }
        return;
    }

    if (ev->ch == NS_KEY_ESC && ev->pressed) s_esc_down_us = esp_timer_get_time();

    if (ui.screen == SCR_LOCK && ev->ch == 'v' && ev->fn) {
        ui.peek_pass = ev->pressed != 0;
        return;
    }
    if (!ev->pressed) return;

    /* Global mute toggle: Fn+M on any screen */
    if (ev->fn && (ev->ch == 'm' || ev->ch == 'M')) {
        ui.sound_on = !ui.sound_on;
        sound_fx_set_enabled(ui.sound_on);
        save_prefs();
        toast(ui.sound_on ? "SOUND: ON" : "SOUND: MUTED");
        return;
    }
    /* Global opt-in BLE Sync Portal toggle: Fn+P (no cable, keeps phone Wi-Fi alive) */
    if (ev->fn && (ev->ch == 'p' || ev->ch == 'P') && !ui.pin_lock_active && ui.screen != SCR_BOOT && ui.backoff_ms == 0) {
        toggle_ble_portal();
        return;
    }
    /* Global direct Bluetooth Keyboard toggle: Fn+B (BLE <-> AIR-GAP, keeps USB-JTAG charge detect intact) */
    if (ev->fn && (ev->ch == 'b' || ev->ch == 'B') && !ui.pin_lock_active && ui.screen != SCR_BOOT && ui.backoff_ms == 0) {
        if (ui.transport == XPORT_BLE) {
            switch_transport(XPORT_AIRGAP);
            if (ui.transport == XPORT_AIRGAP) toast("BT OFF (AIR-GAP)");
        } else {
            switch_transport(XPORT_BLE);
            if (ui.transport == XPORT_BLE) ui.screen = SCR_TRANSPORT;
        }
        return;
    }
    /* Global iOS/iPadOS touch keyboard toggle: Fn+K (Consumer Control 0x01AE AL Keyboard Layout) */
    if (ev->fn && (ev->ch == 'k' || ev->ch == 'K') && !ui.pin_lock_active && ui.screen != SCR_BOOT && ui.backoff_ms == 0) {
        if (ui.transport != XPORT_BLE) {
            toast("BT MODE ONLY");
        } else if (hid_ble_toggle_ios_kbd()) {
            toast("IOS KBD TOGGLE");
        } else {
            ble_hid_status_t bs;
            hid_ble_get_status(&bs);
            if (!bs.connected) toast("CONNECT BLE FIRST");
            else if (!bs.encrypted || !bs.authenticated) toast("PAIR BT FIRST");
            else toast("RE-PAIR FOR FN+K");
        }
        return;
    }
    if (ev->ctrl && (ev->ch == 'l' || ev->ch == 'L')) {
        if (s_main_unlocked) lock_and_wipe("LOCKED / WIPED");
        return;
    }
    if (ui.screen == SCR_BLE_PORTAL) {
        if (ev->ch == NS_KEY_ESC) exit_ble_portal();
        return;
    }
    if (ui.screen == SCR_BOOT) {
        ui.screen = (ui.sd_ok && !ui.vault_exists) ? SCR_SETUP : SCR_LOCK;
        return;
    }

    if (ui.screen == SCR_LOCK) {
        if (ui.backoff_ms > 0) return;
        if (!ui.sd_ok && (ev->ch == 'r' || ev->ch == 'R')) {
            ui.sd_ok = (board_sd_mount() == ESP_OK);
            if (ui.sd_ok) {
                ui.vault_exists = nsk2_file_exists(VAULT_PATH);
                ui.bak_exists = nsk2_file_exists(VAULT_BAK);
                if (!ui.vault_exists) { ui.setup_step = 0; ui.screen = SCR_SETUP; }
                toast("SD MOUNTED OK");
            } else {
                toast("STILL NO SD CARD");
            }
            return;
        }
        if (ui.pin_lock_active) {
            if (ev->ch == NS_KEY_ESC) { s_esc_down_us = 0; (void)display_blackout(); return; }
            if (ev->ch == 'm' || ev->ch == 'M') { lock_and_wipe("WIPED TO MASTER"); return; }
            if (ev->ch == NS_KEY_ENTER) {
                size_t pl = strlen(s_quick_pin);
                if (pl >= 4 && strlen(ui.input_buf) == pl && ns_ct_eq(ui.input_buf, s_quick_pin, pl)) {
                    ns_memzero(ui.input_buf, sizeof ui.input_buf);
                    ui.pin_lock_active = false;
                    ui.pin_fails = 0;
                    ui.screen = SCR_HOME;
                    s_last_input_us = esp_timer_get_time();
                    sound_fx_play(SFX_UNLOCK);
                    toast("PIN UNLOCKED");
                } else {
                    ns_memzero(ui.input_buf, sizeof ui.input_buf);
                    ++ui.pin_fails;
                    if (ui.pin_fails >= 3) {
                        lock_and_wipe("PIN FAIL: WIPED!");
                    } else {
                        sound_fx_play(SFX_DENIED);
                        toast("WRONG PIN");
                    }
                }
                return;
            }
            if (ev->ch == NS_KEY_BS || (ev->ch >= '0' && ev->ch <= '9')) {
                text_append(ui.input_buf, 7, (char)ev->ch);
                if (ui.sound_on) sound_fx_play(SFX_TICK);
            }
            return;
        }
        if (ui.vault_corrupt && ui.bak_exists && (ev->ch == 'r' || ev->ch == 'R')) {
            (void)remove(VAULT_PATH);
            (void)rename(VAULT_BAK, VAULT_PATH);
            ui.vault_corrupt = false;
            toast("RESTORED .BAK");
            return;
        }
        if (ev->ctrl && (ev->ch == 'h' || ev->ch == 'H')) {
            ui.hide_pass_len = !ui.hide_pass_len;
            save_prefs();
            toast(ui.hide_pass_len ? "LENGTH HIDDEN" : "LENGTH SHOWN");
            return;
        }
        if (ev->ch == NS_KEY_ESC) {
            s_esc_down_us = 0;
            (void)display_blackout();
            return;
        }
        if (ev->ch == NS_KEY_ENTER) { try_unlock(); return; }
        if (ev->ch == 'c' && ev->fn) { ui.theme_choice = ui.theme; ui.screen = SCR_COLORS; return; }
        if (ev->ch == 'h' && ev->fn) { ui.menu_sel = 0; ui.screen = SCR_MENU; return; }
        text_append(ui.input_buf, sizeof ui.input_buf, (char)ev->ch);
        if (ui.sound_on) sound_fx_play(SFX_TICK);
        return;
    }

    if (ui.screen == SCR_GUIDE) {
        if (ev->ch == NS_KEY_ESC) {
            if (s_main_unlocked && s_ble_portal_pending) { s_ble_portal_pending = false; enter_ble_portal(); }
            else ui.screen = s_main_unlocked ? SCR_HOME : SCR_LOCK;
            return;
        }
        if (ev->ch == NS_KEY_LEFT && ui.guide_page > 0) { --ui.guide_page; return; }
        if (ev->ch == NS_KEY_ENTER || ev->ch == NS_KEY_RIGHT) {
            if (ui.guide_page < 2) ++ui.guide_page;
            else if (s_main_unlocked && s_ble_portal_pending) { s_ble_portal_pending = false; enter_ble_portal(); }
            else ui.screen = s_main_unlocked ? SCR_HOME : SCR_LOCK;
        }
        return;
    }

    if (ui.screen == SCR_RESET_VAULT) {
        if (ev->ch == NS_KEY_ESC) { ns_memzero(ui.input_buf, sizeof ui.input_buf); ui.screen = SCR_LOCK; return; }
        if (ev->ch == NS_KEY_ENTER) {
            if (strcmp(ui.input_buf, "RESET") == 0) {
                int mv = board_battery_mv();
                if (!ui.sd_ok) { toast("INSERT SD FIRST"); sound_fx_play(SFX_WARN); return; }
                if (board_battery_state(is_usb_power_connected()) == BATT_DISCHARGING && mv > 0 && mv < 3250) { toast("BATT CRITICAL: PLUG USB"); sound_fx_play(SFX_WARN); return; }
                ns_memzero(ui.input_buf, sizeof ui.input_buf);
                (void)remove("/sd/NULLKEY.OLD");
                if (rename(VAULT_PATH, "/sd/NULLKEY.OLD") != 0 && errno != ENOENT) {
                    toast("RESET FAILED: SD IO");
                    sound_fx_play(SFX_DENIED);
                    return;
                }
                ui.vault_exists = false;
                ui.totp_vault_exists = false;
                ui.vault_corrupt = false;
                ui.fail_count = 0;
                s_last_vault_seq = 0;
                if (s_nvs) { (void)nvs_set_u64(s_nvs, "last_seq", 0); (void)nvs_commit(s_nvs); }
                save_prefs();
                ui.setup_step = 0;
                ui.setup_split_mode = false;
                ns_memzero(ui.setup_preview, sizeof ui.setup_preview);
                ui.screen = SCR_SETUP;
                sound_fx_play(SFX_WARN);
                toast("MOVED TO .OLD");
            } else {
                toast("TYPE EXACTLY: RESET");
                sound_fx_play(SFX_DENIED);
            }
            return;
        }
        text_append(ui.input_buf, 12, (char)toupper((unsigned char)ev->ch));
        return;
    }

    if (ui.screen == SCR_SETUP) {
        /* Step 0: Welcome (SD retry, Layout, KDF speed) */
        if (ui.setup_step == 0) {
            if (!ui.sd_ok && (ev->ch == 'r' || ev->ch == 'R')) {
                ui.sd_ok = (board_sd_mount() == ESP_OK);
                if (ui.sd_ok) {
                    ui.vault_exists = nsk2_file_exists(VAULT_PATH);
                    ui.bak_exists = nsk2_file_exists(VAULT_BAK);
                    if (ui.vault_exists) { ui.screen = SCR_LOCK; toast("FOUND EXISTING VAULT"); return; }
                    toast("SD READY!");
                } else {
                    toast("STILL NO SD");
                }
                return;
            }
            if (ev->ch == 'l' || ev->ch == 'L') { ui.layout = (uint8_t)((ui.layout + 1) % LAYOUT_COUNT); save_prefs(); return; }
            if (ev->ch == 'k' || ev->ch == 'K') { ui.setup_kdf_choice = (uint8_t)((ui.setup_kdf_choice + 1) % 3); return; }
            if (ev->ch == NS_KEY_ENTER) {
                if (!ui.sd_ok) { toast("INSERT SD FIRST"); sound_fx_play(SFX_WARN); return; }
                ns_memzero(ui.input_buf, sizeof ui.input_buf);
                ns_memzero(ui.setup_preview, sizeof ui.setup_preview);
                ui.setup_split_mode = true;
                ui.setup_bits = 0;
                ui.setup_step = 1;
            }
            return;
        }
        /* Step 5: Optional session Quick-PIN (RAM only, never written to SD/NVS) */
        if (ui.setup_step == 5) {
            if (ev->ch == 's' || ev->ch == 'S' || ev->ch == NS_KEY_ESC) {
                ns_memzero(ui.input_buf, sizeof ui.input_buf);
                ns_memzero(s_quick_pin, sizeof s_quick_pin);
                ui.has_quick_pin = false;
                ui.guide_page = 0;
                ui.screen = SCR_GUIDE;
                return;
            }
            if (ev->ch == NS_KEY_ENTER) {
                size_t pl = strlen(ui.input_buf);
                if (pl < 4 || pl > 6) { toast("USE 4-6 DIGITS OR S"); sound_fx_play(SFX_WARN); return; }
                strcpy(s_quick_pin, ui.input_buf);
                ns_memzero(ui.input_buf, sizeof ui.input_buf);
                ui.has_quick_pin = true;
                ui.guide_page = 0;
                ui.screen = SCR_GUIDE;
                sound_fx_play(SFX_UNLOCK);
                toast("QUICK PIN ARMED");
                return;
            }
            if (ev->ch == NS_KEY_BS || (ev->ch >= '0' && ev->ch <= '9')) {
                text_append(ui.input_buf, 7, (char)ev->ch);
                if (ui.sound_on) sound_fx_play(SFX_TICK);
            }
            return;
        }
        /* Steps 1 (master), 2 (confirm) — SINGLE 1-PASS SETUP (2 separate menus after login!) */
        if (ev->ch == NS_KEY_ESC) {
            ns_memzero(ui.input_buf, sizeof ui.input_buf);
            if (ui.setup_step == 2) {
                strncpy(ui.input_buf, s_setup_master_tmp, sizeof ui.input_buf - 1);
                ui.setup_bits = ns_passphrase_bits(ui.input_buf);
                ui.setup_step = 1;
            } else {
                ns_memzero(s_setup_master_tmp, sizeof s_setup_master_tmp);
                ns_memzero(ui.setup_preview, sizeof ui.setup_preview);
                ui.setup_step = 0;
            }
            return;
        }
        if (ui.setup_step == 1 && ev->ctrl && (ev->ch == 'r' || ev->ch == 'R')) {
            (void)ns_gen_diceware(ui.setup_preview, sizeof ui.setup_preview, 6);
            strncpy(ui.input_buf, ui.setup_preview, sizeof ui.input_buf - 1);
            ui.setup_bits = ns_passphrase_bits(ui.input_buf);
            sound_fx_play(SFX_TICK);
            toast("WRITE THESE 6 WORDS!");
            return;
        }
        if (ev->ch == NS_KEY_ENTER) {
            if (ui.setup_step == 1) {
                if (strlen(ui.input_buf) < 8) { toast("MIN 8 CHARS!"); sound_fx_play(SFX_WARN); return; }
                strncpy(s_setup_master_tmp, ui.input_buf, sizeof s_setup_master_tmp - 1);
                s_setup_master_tmp[sizeof s_setup_master_tmp - 1] = '\0';
                ns_memzero(ui.input_buf, sizeof ui.input_buf);
                ui.setup_bits = 0;
                ui.setup_step = 2;
                toast("RE-TYPE TO CONFIRM");
                return;
            }
            /* Step 2: confirm Master and create single encrypted /sd/NULLKEY.VLT */
            size_t ml = strlen(s_setup_master_tmp);
            if (strlen(ui.input_buf) != ml || !ns_ct_eq(ui.input_buf, s_setup_master_tmp, ml)) {
                ns_memzero(ui.input_buf, sizeof ui.input_buf);
                ui.setup_bits = 0;
                sound_fx_play(SFX_DENIED);
                toast("MISMATCH! ESC TO VIEW");
                return;
            }
            int mv = board_battery_mv();
            if (board_battery_state(is_usb_power_connected()) == BATT_DISCHARGING && mv > 0 && mv < 3250) {
                toast("BATT CRITICAL: PLUG USB");
                sound_fx_play(SFX_WARN);
                return;
            }
            s_kdf_iters = KDF_OPTIONS[ui.setup_kdf_choice % 3];
            vault_wipe(&s_main_vault);
            s_main_vault.vault_seq = 1;
            vault_err_t cerr = nsk2_save_file(VAULT_PATH, VAULT_BAK, &s_main_vault, s_setup_master_tmp, NULL,
                                              s_kdf_iters, 0);
            if (cerr != VLT_OK) {
                char m[32]; snprintf(m, sizeof m, "CREATE ERR: %s", err_name(cerr));
                strncpy(ui.input_buf, s_setup_master_tmp, sizeof ui.input_buf - 1);
                ui.setup_bits = ns_passphrase_bits(ui.input_buf);
                ui.setup_step = 1;
                toast(m); sound_fx_play(SFX_DENIED); return;
            }
            strncpy(s_session_master, s_setup_master_tmp, sizeof s_session_master - 1);
            s_main_unlocked = true;
            ui.vault_exists = true;
            ui.totp_vault_exists = false;
            ns_memzero(s_setup_master_tmp, sizeof s_setup_master_tmp);
            ns_memzero(ui.input_buf, sizeof ui.input_buf);
            ns_memzero(ui.setup_preview, sizeof ui.setup_preview);
            rebuild_view();
            refilter();
            ui.setup_step = 5;
            sound_fx_play(SFX_UNLOCK);
            toast("VAULT CREATED!");
            return;
        }
        if (ui.setup_step == 1) ui.setup_preview[0] = '\0';
        text_append(ui.input_buf, sizeof ui.input_buf, (char)ev->ch);
        ui.setup_bits = ns_passphrase_bits(ui.input_buf);
        return;
    }

    if (ui.screen == SCR_HOME) {
        if (ev->ch == NS_KEY_LEFT || ev->ch == NS_KEY_UP)   { ui.home_sel = 0; return; }
        if (ev->ch == NS_KEY_RIGHT || ev->ch == NS_KEY_DOWN){ ui.home_sel = 1; return; }
        if (ev->ch == NS_KEY_TAB) { ui.home_sel = (uint8_t)(ui.home_sel ^ 1u); return; }
        if (ev->ch == '1' || (ev->ch == NS_KEY_ENTER && ui.home_sel == 0)) {
            ui.detail_is_totp = false;
            ui.sel = 0;
            refilter();
            ui.screen = SCR_HUB;
            return;
        }
        if (ev->ch == '2' || (ev->ch == NS_KEY_ENTER && ui.home_sel == 1)) {
            ui.totp_sel = 0;
            ui.screen = SCR_TOTP_WALL;
            return;
        }
        if (ev->ch == 'h' && ev->fn) { ui.menu_sel = 0; ui.screen = SCR_MENU; return; }
        if (ev->ch == 'c' && ev->fn) { ui.theme_choice = ui.theme; ui.screen = SCR_COLORS; return; }
        if (ev->ch == 'g' && ev->fn) { ui.pose = BUDDY_IDLE; ui.screen = SCR_FACES; return; }
        if (ev->ch == 't' && ev->fn) { ui.totp_sel = 0; ui.screen = SCR_TOTP_WALL; }
        return;
    }

    if (ui.screen == SCR_LINK_PICK) {
        int aidxs[VAULT_MAX_ENTRIES];
        int ac = collect_acct_idxs(aidxs, (int)VAULT_MAX_ENTRIES);
        int total = 1 + ac;
        if (ev->ch == NS_KEY_ESC) { ui.screen = SCR_TOTP_WALL; return; }
        if (ev->ch == NS_KEY_UP)   { ui.link_sel = (ui.link_sel + total - 1) % total; return; }
        if (ev->ch == NS_KEY_DOWN) { ui.link_sel = (ui.link_sel + 1) % total; return; }
        if (ev->ch == NS_KEY_ENTER && ui.link_totp_idx >= 0 && ui.link_totp_idx < s_main_vault.count) {
            vault_entry_t *te = &s_main_vault.entries[ui.link_totp_idx];
            char prev_note[ENTRY_NOTE_MAX];
            memcpy(prev_note, te->note, sizeof prev_note);
            if (ui.link_sel == 0) {
                set_note_link(te->note, sizeof te->note, NULL);
                if (save_active_vault()) toast("UNLINKED");
                else memcpy(te->note, prev_note, sizeof te->note);
            } else {
                const char *at = s_main_vault.entries[aidxs[ui.link_sel - 1]].title;
                set_note_link(te->note, sizeof te->note, at);
                if (save_active_vault()) {
                    char m[36]; snprintf(m, sizeof m, "LINKED -> %.20s", at);
                    toast(m);
                } else {
                    memcpy(te->note, prev_note, sizeof te->note);
                }
            }
            ns_memzero(prev_note, sizeof prev_note);
            ui.screen = SCR_TOTP_WALL;
        }
        return;
    }

    if (ui.screen == SCR_COLORS) {
        if (ev->ch == NS_KEY_LEFT)  ui.theme_choice = (uint8_t)((ui.theme_choice + 99) % 100);
        else if (ev->ch == NS_KEY_RIGHT) ui.theme_choice = (uint8_t)((ui.theme_choice + 1) % 100);
        else if (ev->ch == NS_KEY_UP)    ui.theme_choice = (uint8_t)((ui.theme_choice + 90) % 100);
        else if (ev->ch == NS_KEY_DOWN)  ui.theme_choice = (uint8_t)((ui.theme_choice + 10) % 100);
        else if (ev->ch == NS_KEY_ENTER) { ui.theme = ui.theme_choice; save_prefs(); ui.screen = s_main_unlocked ? SCR_HOME : SCR_LOCK; }
        else if (ev->ch == NS_KEY_ESC)   ui.screen = s_main_unlocked ? SCR_HOME : SCR_LOCK;
        return;
    }

    if (ui.screen == SCR_FACES) {
        if (ev->ch == NS_KEY_RIGHT) ui.pose = (buddy_pose_t)((ui.pose + 1) % 100);
        else if (ev->ch == NS_KEY_LEFT) ui.pose = (buddy_pose_t)((ui.pose + 99) % 100);
        else if (ev->ch == NS_KEY_DOWN) ui.pose = (buddy_pose_t)((ui.pose + 10) % 100);
        else if (ev->ch == NS_KEY_UP)   ui.pose = (buddy_pose_t)((ui.pose + 90) % 100);
        else if (ev->ch == NS_KEY_ESC || ev->ch == 'g') ui.screen = SCR_HOME;
        return;
    }

    if (ui.screen == SCR_MENU) {
        if (ev->ch == NS_KEY_ESC) { ui.screen = s_main_unlocked ? SCR_HOME : SCR_LOCK; return; }
        if (ev->ch == 't' && ev->fn && s_main_unlocked) { ui.totp_sel = 0; ui.screen = SCR_TOTP_WALL; return; }
        if (ev->ch == NS_KEY_UP)   { ui.menu_sel = (ui.menu_sel + 13) % 14; return; }
        if (ev->ch == NS_KEY_DOWN) { ui.menu_sel = (ui.menu_sel + 1) % 14; return; }
        if (ev->ch == NS_KEY_ENTER) {
            switch (ui.menu_sel) {
            case 0: ui.lock_skin = (uint8_t)((ui.lock_skin + 1) % NK_SKIN_COUNT); save_prefs(); toast(nk_skin_name(ui.lock_skin)); break;
            case 1: ui.theme_choice = ui.theme; ui.screen = SCR_COLORS; break;
            case 2:
                toggle_ble_portal();
                if (s_ble_portal_pending && !s_main_unlocked) ui.screen = SCR_LOCK;
                break;
            case 3: ui.screen = SCR_TRANSPORT; break;
            case 4: ui.layout = (uint8_t)((ui.layout + 1) % LAYOUT_COUNT); save_prefs(); toast(nk_layout_code(ui.layout)); break;
            case 5: ui.lock_timeout_sec = ui.lock_timeout_sec == 30 ? 60 : ui.lock_timeout_sec == 60 ? 120 : ui.lock_timeout_sec == 120 ? 255 : 30; save_prefs(); break;
            case 6:
                ui.screen_timeout_sec = ui.screen_timeout_sec == 15 ? 30 :
                                        ui.screen_timeout_sec == 30 ? 60 :
                                        ui.screen_timeout_sec == 60 ? 120 :
                                        ui.screen_timeout_sec == 120 ? 0 : 15;
                save_prefs();
                if (ui.screen_timeout_sec) {
                    char sm[24]; snprintf(sm, sizeof sm, "SCREEN OFF: %uS", (unsigned)ui.screen_timeout_sec);
                    toast(sm);
                } else {
                    toast("SCREEN OFF: NEVER");
                }
                break;
            case 7: ui.hide_pass_len = !ui.hide_pass_len; save_prefs(); break;
            case 8: ui.sound_on = !ui.sound_on; sound_fx_set_enabled(ui.sound_on); save_prefs(); break;
            case 9: ui.reduced_motion = !ui.reduced_motion; save_prefs(); break;
            case 10: ui.pose = BUDDY_IDLE; ui.screen = SCR_FACES; break;
            case 11: ui.clk_cursor = 0; ui.screen = SCR_CLOCK_SYNC; break;
            case 12: ui.guide_page = 0; ui.screen = SCR_GUIDE; break;
            case 13:
                if (s_main_unlocked) toast("LOCK FIRST (CTRL+L)");
                else { ns_memzero(ui.input_buf, sizeof ui.input_buf); ui.screen = SCR_RESET_VAULT; }
                break;
            }
        }
        return;
    }

    if (ui.screen == SCR_TRANSPORT) {
        if (ev->ch == NS_KEY_ESC) { ui.forget_confirm = false; ui.screen = s_main_unlocked ? SCR_HOME : SCR_LOCK; return; }
        if (ev->ch == '1') switch_transport(XPORT_USB);
        else if (ev->ch == '2') switch_transport(XPORT_BLE);
        else if (ev->ch == '3') switch_transport(XPORT_AIRGAP);
        else if (ev->ch == 'b' || ev->ch == 'B') {
            ui.prefer_ble_boot = !ui.prefer_ble_boot;
            save_prefs();
            toast(ui.prefer_ble_boot ? "BOOT DEFAULT: BLE" : "BOOT DEFAULT: USB");
        } else if (ev->ch == 'u' || ev->ch == 'U') {
            if (s_main_unlocked) { toast("LOCK FIRST (^L)"); return; }
            ui.usb_pure_hid = !ui.usb_pure_hid;
            ui.prefer_ble_boot = false;
            save_prefs();
            toast(ui.usb_pure_hid ? "USB->PURE HID (REBOOT)" : "USB->HID+SYNC (REBOOT)");
            paint_frame_now();
            vTaskDelay(pdMS_TO_TICKS(600));
            esp_restart();
        } else if (ev->ch == 's' || ev->ch == 'S') {
            ui.ble_slot = (uint8_t)((ui.ble_slot + 1) % 3);
            save_prefs();
            if (ui.transport == XPORT_BLE) {
                if (hid_ble_readvertise(ui.ble_slot)) toast("SLOT CHANGED & ADV");
                else toast("RE-ADV FAILED");
            } else {
                char sm[24]; snprintf(sm, sizeof sm, "BT SLOT %u SELECTED", (unsigned)(ui.ble_slot + 1));
                toast(sm);
            }
        } else if (ev->ch == 'l' || ev->ch == 'L') { ui.layout = (uint8_t)((ui.layout + 1) % LAYOUT_COUNT); save_prefs(); toast(nk_layout_code(ui.layout)); }
        else if (ev->ch == 'd' || ev->ch == 'D') {
            ui.cadence_ms = ui.cadence_ms == 5 ? 12 : ui.cadence_ms == 12 ? 25 : ui.cadence_ms == 25 ? 40 : 5;
            save_prefs();
        } else if ((ev->ch == 'r' || ev->ch == 'R') && ui.transport == XPORT_BLE) {
            if (hid_ble_readvertise(ui.ble_slot)) toast("BLE RE-ADVERTISING");
            else toast("BLE RE-ADV FAILED");
        } else if (ev->ch == 'f' || ev->ch == 'F') {
            if (!ui.forget_confirm) { ui.forget_confirm = true; toast("PRESS F AGAIN: CLEAR"); return; }
            ui.forget_confirm = false;
            if (hid_ble_forget_all_bonds()) toast("BLE BONDS CLEARED");
            else toast("START BLE FIRST (2)");
        }
        return;
    }

    if (ui.screen == SCR_CLOCK_SYNC) {
        if (ev->ch == NS_KEY_ESC) { ui.screen = s_main_unlocked ? SCR_TOTP_WALL : SCR_LOCK; return; }
        if (ui.clk_cursor != 2 && ev->ch >= '1' && ev->ch <= '4') {
            ui.clk_cursor = ev->ch - '1';
            return;
        }
        if (ui.clk_cursor == 2 && ev->ch != NS_KEY_ENTER && ev->ch != NS_KEY_UP && ev->ch != NS_KEY_DOWN) {
            text_append(ui.manual_time, sizeof ui.manual_time, (char)ev->ch);
            return;
        }
        if (ev->ch == NS_KEY_UP)   { ui.clk_cursor = (ui.clk_cursor + 3) % 4; return; }
        if (ev->ch == NS_KEY_DOWN) { ui.clk_cursor = (ui.clk_cursor + 1) % 4; return; }
        if (ev->ch == NS_KEY_ENTER) {
            if (ui.clk_cursor == 0) {
                uint64_t utc = 0;
                if (clock_rtc_probe_and_load(&utc)) { record_epoch(utc, CLK_RTC); toast("RTC SYNCED"); }
                else toast("NO I2C RTC FOUND");
            } else if (ui.clk_cursor == 1) {
                toast("SEND: TIME <EPOCH>");
            } else if (ui.clk_cursor == 2) {
                uint64_t utc = 0;
                if (clock_parse_manual_utc(ui.manual_time, &utc)) {
                    record_epoch(utc, CLK_MANUAL);
                    (void)clock_rtc_save(utc);
                    toast("CLOCK SET (MAN)");
                } else toast("USE YYYY-MM-DD HH:MM");
            } else if (ui.clk_cursor == 3) {
                enter_ble_portal();
            }
        }
        return;
    }

    if (ui.screen == SCR_REVEAL_QR) {
        if (ev->ch == NS_KEY_ESC || ev->ch == 'v' || ev->ch == 'V') {
            ns_memzero(&s_qr, sizeof s_qr);
            ui.qr = NULL;
            ui.screen = SCR_DETAIL;
            return;
        }
        if (ev->ch == 'q' || ev->ch == 'Q') {
            ui.qr_mode = !ui.qr_mode;
            if (ui.qr_mode) {
                ns_memzero(&s_qr, sizeof s_qr);
                const vault_entry_t *e = get_entry_at(ui.detail_idx);
                if (e && qr_encode_bytes((const uint8_t *)e->password, strlen(e->password), &s_qr)) ui.qr = &s_qr;
                else ui.qr = NULL;
            }
        }
        return;
    }

    if (ui.screen == SCR_ADD_EDIT) {
        if (ui.edit_is_totp) {
            if (ev->ch == NS_KEY_ESC) { ns_memzero(&ui.draft, sizeof ui.draft); ui.screen = SCR_TOTP_WALL; return; }
            if (ev->ch == NS_KEY_UP)   { ui.edit_field = (ui.edit_field + 5) % 6; return; }
            if (ev->ch == NS_KEY_DOWN) { ui.edit_field = (ui.edit_field + 1) % 6; return; }
            if (ui.edit_field == 3) {
                if (ev->ch == ' ' || ev->ch == NS_KEY_ENTER) ui.draft.totp_alg = (uint8_t)((ui.draft.totp_alg + 1) % 3);
                else if (ev->ch == 'd' || ev->ch == 'D') ui.draft.totp_digits = (ui.draft.totp_digits == 8) ? 6 : 8;
                else if (ev->ch == 'p' || ev->ch == 'P') ui.draft.totp_period = (ui.draft.totp_period == 60) ? 30 : 60;
                return;
            }
            if (ui.edit_field == 5 && ev->ch == NS_KEY_ENTER) {
                if (!ui.draft.title[0]) { toast("TITLE REQUIRED"); return; }
                uint8_t tmp[64];
                if (!ui.draft.totp_secret[0] || totp_base32_decode(ui.draft.totp_secret, tmp, sizeof tmp) <= 0) {
                    ns_memzero(tmp, sizeof tmp);
                    toast("INVALID BASE32"); return;
                }
                ns_memzero(tmp, sizeof tmp);
                ui.draft.type = ENTRY_TOTP_ONLY;
                ui.draft.flags |= ENTRY_FLAG_HAS_TOTP;
                if (!ui.draft.totp_digits) ui.draft.totp_digits = 6;
                if (!ui.draft.totp_period) ui.draft.totp_period = 30;
                vault_entry_t *prev = NULL;
                if (ui.edit_idx < 0) {
                    if (s_main_vault.count >= VAULT_MAX_ENTRIES) { toast("VAULT FULL"); return; }
                    s_main_vault.entries[s_main_vault.count++] = ui.draft;
                } else if (ui.edit_idx < s_main_vault.count) {
                    prev = (vault_entry_t *)malloc(sizeof *prev);
                    if (prev) *prev = s_main_vault.entries[ui.edit_idx];
                    s_main_vault.entries[ui.edit_idx] = ui.draft;
                }
                if (save_active_vault()) {
                    ns_memzero(&ui.draft, sizeof ui.draft);
                    toast("2FA SAVED");
                    ui.screen = SCR_TOTP_WALL;
                } else if (ui.edit_idx < 0 && s_main_vault.count > 0) {
                    ns_memzero(&s_main_vault.entries[--s_main_vault.count], sizeof s_main_vault.entries[0]);
                } else if (prev && ui.edit_idx >= 0 && ui.edit_idx < s_main_vault.count) {
                    s_main_vault.entries[ui.edit_idx] = *prev;
                }
                if (prev) { ns_memzero(prev, sizeof *prev); free(prev); }
                return;
            }
            if (ui.edit_field == 0) text_append(ui.draft.title, sizeof ui.draft.title, (char)ev->ch);
            else if (ui.edit_field == 1) text_append(ui.draft.username, sizeof ui.draft.username, (char)ev->ch);
            else if (ui.edit_field == 2) text_append(ui.draft.totp_secret, sizeof ui.draft.totp_secret, (char)ev->ch);
            else if (ui.edit_field == 4) text_append(ui.draft.note, sizeof ui.draft.note, (char)ev->ch);
            return;
        }
        if (ev->ch == NS_KEY_ESC) { ns_memzero(&ui.draft, sizeof ui.draft); ui.screen = SCR_HUB; return; }
        if (ev->ch == NS_KEY_UP)   { ui.edit_field = (ui.edit_field + 6) % 7; return; }
        if (ev->ch == NS_KEY_DOWN) { ui.edit_field = (ui.edit_field + 1) % 7; return; }
        if (ev->ch == 'g' && ev->ctrl) {
            (void)ns_gen_password(ui.draft.password, 20, GEN_LOWER | GEN_UPPER | GEN_DIGITS | GEN_SYMBOLS);
            toast("GENERATED 20-CH PASS");
            return;
        }
        if (ui.edit_field == 0 && (ev->ch == ' ' || ev->ch == NS_KEY_ENTER)) {
            ui.draft.type = (ui.draft.type == ENTRY_NOTE) ? ENTRY_LOGIN : ENTRY_NOTE; return;
        }
        if (ui.edit_field == 5 && (ev->ch == ' ' || ev->ch == NS_KEY_ENTER)) { ui.draft.flags ^= ENTRY_FLAG_FAV; return; }
        if (ui.edit_field == 6 && ev->ch == NS_KEY_ENTER) {
            if (!ui.draft.title[0]) { toast("TITLE REQUIRED"); return; }
            vault_entry_t *prev = NULL;
            vault_entry_t *prev_totp = NULL;
            int linked_idx = -1;
            if (ui.edit_idx < 0) {
                if (s_main_vault.count >= VAULT_MAX_ENTRIES) { toast("VAULT FULL"); return; }
                s_main_vault.entries[s_main_vault.count++] = ui.draft;
            } else if (ui.edit_idx < s_main_vault.count) {
                prev = (vault_entry_t *)malloc(sizeof *prev);
                if (prev) *prev = s_main_vault.entries[ui.edit_idx];
                if (strcmp(s_main_vault.entries[ui.edit_idx].title, ui.draft.title) != 0) {
                    linked_idx = portal_find_linked_totp_idx(&s_main_vault, s_main_vault.entries[ui.edit_idx].title);
                    if (linked_idx >= 0) {
                        prev_totp = (vault_entry_t *)malloc(sizeof *prev_totp);
                        if (prev_totp) *prev_totp = s_main_vault.entries[linked_idx];
                        set_note_link(s_main_vault.entries[linked_idx].note,
                                      sizeof s_main_vault.entries[linked_idx].note,
                                      ui.draft.title);
                    }
                }
                s_main_vault.entries[ui.edit_idx] = ui.draft;
            }
            if (save_active_vault()) {
                ns_memzero(&ui.draft, sizeof ui.draft);
                toast("ACCOUNT SAVED");
                ui.screen = SCR_HUB;
            } else if (ui.edit_idx < 0 && s_main_vault.count > 0) {
                ns_memzero(&s_main_vault.entries[--s_main_vault.count], sizeof s_main_vault.entries[0]);
            } else {
                if (prev && ui.edit_idx >= 0 && ui.edit_idx < s_main_vault.count) {
                    s_main_vault.entries[ui.edit_idx] = *prev;
                }
                if (prev_totp && linked_idx >= 0 && linked_idx < s_main_vault.count) {
                    s_main_vault.entries[linked_idx] = *prev_totp;
                }
            }
            if (prev_totp) { ns_memzero(prev_totp, sizeof *prev_totp); free(prev_totp); }
            if (prev) { ns_memzero(prev, sizeof *prev); free(prev); }
            return;
        }
        if (ui.edit_field == 1) text_append(ui.draft.title, sizeof ui.draft.title, (char)ev->ch);
        else if (ui.edit_field == 2) text_append(ui.draft.username, sizeof ui.draft.username, (char)ev->ch);
        else if (ui.edit_field == 3) text_append(ui.draft.password, sizeof ui.draft.password, (char)ev->ch);
        else if (ui.edit_field == 4) text_append(ui.draft.note, sizeof ui.draft.note, (char)ev->ch);
        return;
    }

    if (ui.screen == SCR_TOTP_WALL) {
        if (ev->ch == NS_KEY_ESC) { ui.screen = SCR_HOME; return; }
        if (ev->ch == 's' || ev->ch == 'S') { ui.clk_cursor = 0; ui.screen = SCR_CLOCK_SYNC; return; }
        if (ev->ch == '-') {
            ui.clk_nudge_sec -= ev->fn ? 30 : 1;
            if (ui.clk_nudge_sec < -3600) ui.clk_nudge_sec = -3600;
            char nm[24]; snprintf(nm, sizeof nm, "NUDGE %+dS", (int)ui.clk_nudge_sec);
            toast(nm); return;
        }
        if (ev->ch == '+' || ev->ch == '=') {
            ui.clk_nudge_sec += ev->fn ? 30 : 1;
            if (ui.clk_nudge_sec > 3600) ui.clk_nudge_sec = 3600;
            char nm[24]; snprintf(nm, sizeof nm, "NUDGE %+dS", (int)ui.clk_nudge_sec);
            toast(nm); return;
        }
        int tidxs[VAULT_MAX_ENTRIES];
        int tc = collect_totp_idxs(tidxs, (int)VAULT_MAX_ENTRIES);
        if (ui.totp_sel >= tc) ui.totp_sel = tc > 0 ? tc - 1 : 0;
        if (ev->ch == NS_KEY_UP && tc > 0)   { ui.totp_sel = (ui.totp_sel + tc - 1) % tc; return; }
        if (ev->ch == NS_KEY_DOWN && tc > 0) { ui.totp_sel = (ui.totp_sel + 1) % tc; return; }
        if (ev->ch == 'n' && ev->ctrl) {
            ns_memzero(&ui.draft, sizeof ui.draft);
            ui.draft.type = ENTRY_TOTP_ONLY;
            ui.draft.totp_digits = 6; ui.draft.totp_period = 30;
            ui.edit_is_totp = true; ui.edit_idx = -1; ui.edit_field = 0;
            ui.screen = SCR_ADD_EDIT;
            return;
        }
        if ((ev->ch == 'l' || ev->ch == 'L') && tc > 0) {
            ui.link_totp_idx = tidxs[ui.totp_sel];
            ui.link_sel = 0;
            ui.screen = SCR_LINK_PICK;
            return;
        }
        if ((ev->ch == 'e' || ev->ch == 'E') && tc > 0) {
            ui.edit_is_totp = true;
            ui.edit_idx = tidxs[ui.totp_sel];
            ui.draft = s_main_vault.entries[ui.edit_idx];
            ui.edit_field = 0;
            ui.screen = SCR_ADD_EDIT;
            return;
        }
        if (ev->ch == NS_KEY_ENTER && tc > 0) {
            ui.detail_is_totp = true;
            ui.detail_idx = tidxs[ui.totp_sel];
            ui.armed = ARM_TOTP;
            ui.del_confirm = false;
            ui.screen = SCR_DETAIL;
        }
        return;
    }

    if (ui.screen == SCR_DETAIL) {
        if (ev->ch == NS_KEY_ESC) {
            if (ui.armed) { ui.armed = ARM_NONE; toast("DISARMED"); return; }
            ui.del_confirm = false;
            ui.screen = ui.detail_is_totp ? SCR_TOTP_WALL : SCR_HUB;
            return;
        }
        if (!ui.detail_is_totp && ev->ch == '1') { ui.armed = ARM_USER; sound_fx_play(SFX_ARM); return; }
        if (!ui.detail_is_totp && ev->ch == '2') { ui.armed = ARM_PASS; sound_fx_play(SFX_ARM); return; }
        if (!ui.detail_is_totp && ev->ch == '3') { ui.armed = ARM_FULL; sound_fx_play(SFX_ARM); return; }
        if (ev->ch == 't' && ev->fn) { ui.totp_sel = 0; ui.screen = SCR_TOTP_WALL; return; }
        if (ev->ch == '4') {
            if (ui.detail_is_totp) {
                ui.armed = ARM_TOTP; sound_fx_play(SFX_ARM);
            } else {
                const vault_entry_t *ae = get_entry_at(ui.detail_idx);
                if (ae && (ae->totp_secret[0] || find_linked_totp(ae->title))) {
                    ui.armed = ARM_TOTP; sound_fx_play(SFX_ARM);
                } else {
                    toast("NO 2FA LINKED");
                }
            }
            return;
        }
        if (ev->ch == '5' && !ui.detail_is_totp) { ui.armed = ARM_NOTE; sound_fx_play(SFX_ARM); return; }
        if (ev->ch == 'l' && ui.detail_is_totp) {
            ui.link_totp_idx = ui.detail_idx;
            ui.link_sel = 0;
            ui.screen = SCR_LINK_PICK;
            return;
        }
        if (ev->ch == 's' && ui.detail_is_totp) { ui.clk_cursor = 0; ui.screen = SCR_CLOCK_SYNC; return; }
        if (ev->ch == NS_KEY_ENTER && ui.armed) { execute_armed_type(); return; }
        if (!ui.detail_is_totp && (ev->ch == 'v' || ev->ch == 'q')) {
            ui.qr_mode = (ev->ch == 'q');
            if (ui.qr_mode) {
                const vault_entry_t *e = get_entry_at(ui.detail_idx);
                if (e) (void)qr_encode_bytes((const uint8_t *)e->password, strlen(e->password), &s_qr);
                ui.qr = &s_qr;
            }
            ui.reveal_rem_sec = 15;
            s_reveal_until_us = esp_timer_get_time() + 15000000LL;
            ui.screen = SCR_REVEAL_QR;
            return;
        }
        if (ev->ch == 'e' && ui.detail_idx >= 0 && ui.detail_idx < s_main_vault.count) {
            ui.edit_is_totp = ui.detail_is_totp;
            ui.edit_idx = ui.detail_idx;
            ui.draft = s_main_vault.entries[ui.detail_idx];
            ui.edit_field = ui.detail_is_totp ? 0 : 1;
            ui.screen = SCR_ADD_EDIT;
            return;
        }
        if (ev->ch == 'd' && ui.detail_idx >= 0 && ui.detail_idx < s_main_vault.count) {
            if (!ui.del_confirm) { ui.del_confirm = true; toast("PRESS D AGAIN TO ERASE"); return; }
            vault_entry_t *saved = (vault_entry_t *)malloc(sizeof *saved);
            if (!saved) { toast("OOM"); return; }
            int del_i = ui.detail_idx;
            uint16_t orig_c = s_main_vault.count;
            *saved = s_main_vault.entries[del_i];
            for (int i = del_i; i + 1 < s_main_vault.count; ++i)
                s_main_vault.entries[i] = s_main_vault.entries[i + 1];
            --s_main_vault.count;
            ns_memzero(&s_main_vault.entries[s_main_vault.count], sizeof s_main_vault.entries[0]);
            ui.del_confirm = false;
            if (save_active_vault()) {
                ui.screen = ui.detail_is_totp ? SCR_TOTP_WALL : SCR_HUB;
                toast(ui.detail_is_totp ? "2FA ERASED" : "ERASED");
            } else {
                for (int i = orig_c - 1; i > del_i; --i)
                    s_main_vault.entries[i] = s_main_vault.entries[i - 1];
                s_main_vault.entries[del_i] = *saved;
                s_main_vault.count = orig_c;
            }
            ns_memzero(saved, sizeof *saved);
            free(saved);
            return;
        }
        return;
    }

    /* SCR_HUB (Pass 1 Accounts menu) */
    if (ev->ch == NS_KEY_ESC)  { ui.screen = SCR_HOME; return; }
    if (ev->ch == NS_KEY_UP)   { if (ui.hit_count) ui.sel = (ui.sel + ui.hit_count - 1) % ui.hit_count; return; }
    if (ev->ch == NS_KEY_DOWN) { if (ui.hit_count) ui.sel = (ui.sel + 1) % ui.hit_count; return; }
    if (ev->ch == NS_KEY_LEFT) { if (ui.hit_count > 4) ui.sel = (ui.sel + ui.hit_count - 4) % ui.hit_count; return; }
    if (ev->ch == NS_KEY_RIGHT){ if (ui.hit_count > 4) ui.sel = (ui.sel + 4) % ui.hit_count; return; }
    if (ev->ch == NS_KEY_TAB)  { ui.cat_filter = (uint8_t)((ui.cat_filter + 1) % 4); refilter(); return; }
    if (ev->ch == NS_KEY_ENTER && ui.hit_count > 0) {
        ui.detail_is_totp = false;
        ui.detail_idx = ui.hits[ui.sel];
        ui.armed = ARM_NONE;
        ui.del_confirm = false;
        ui.screen = SCR_DETAIL;
        return;
    }
    if (ev->ch == 'n' && ev->ctrl) {
        ns_memzero(&ui.draft, sizeof ui.draft);
        ui.edit_is_totp = false;
        ui.edit_idx = -1; ui.edit_field = 1;
        ui.screen = SCR_ADD_EDIT;
        return;
    }
    if (ev->ch == 't' && ev->fn) {
        ui.totp_sel = 0;
        ui.screen = SCR_TOTP_WALL;
        return;
    }
    if (ev->ch == 'c' && ev->fn) { ui.theme_choice = ui.theme; ui.screen = SCR_COLORS; return; }
    if (ev->ch == 'g' && ev->fn) { ui.pose = BUDDY_IDLE; ui.screen = SCR_FACES; return; }
    if (ev->ch == 'h' && ev->fn) { ui.menu_sel = 0; ui.screen = SCR_MENU; return; }
    if (ev->ch == NS_KEY_BS || (ev->ch >= 32 && ev->ch <= 126 && !ev->fn && !ev->ctrl)) {
        text_append(ui.query, sizeof ui.query, (char)ev->ch);
        ui.sel = 0;
        refilter();
    }
}

static void update_led(void)
{
    uint8_t r = 0, g = 0, b = 0;
    nk_theme_rgb(ui.theme, &r, &g, &b);
    if (ui.portal_active) {
        bool on = ((ui.ms / 140) & 1) != 0;
        board_led_rgb(on ? 32 : 0, on ? 22 : 0, on ? 6 : 0);
    } else if (ui.backoff_ms > 0) {
        bool on = ((ui.ms / 180) & 1) != 0;
        board_led_rgb(on ? 32 : 0, 0, 0);
    } else if (ui.ble_pairing) {
        bool on = ((ui.ms / 300) & 1) != 0;
        board_led_rgb(0, on ? 18 : 0, on ? 28 : 0);
    } else if (ui.armed) {
        board_led_rgb(24, 14, 0);
    } else if (s_main_unlocked) {
        board_led_rgb(r / 20, g / 20, b / 20);
    } else {
        uint8_t dim = (uint8_t)((ui.ms / 1200) & 1 ? 6 : 2);
        board_led_rgb(r / (255 / dim + 1), g / (255 / dim + 1), b / (255 / dim + 1));
    }
}

void app_main(void)
{
    esp_err_t nerr = nvs_flash_init();
    if (nerr == ESP_ERR_NVS_NO_FREE_PAGES || nerr == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nerr = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nerr);
    (void)nvs_open("nullkey", NVS_READWRITE, &s_nvs);
    load_prefs();

    const esp_partition_t *run = esp_ota_get_running_partition();
    ui.ota_slot = run ? run->label : "app";

    ESP_ERROR_CHECK(display_init());
    (void)keyboard_init();
    (void)board_led_init();
    /* Gather hardware SAR-ADC noise entropy BEFORE initializing adc_oneshot (radio-off safe CSPRNG!) */
    bootloader_random_enable();
    uint8_t boot_seed[64];
    esp_fill_random(boot_seed, sizeof boot_seed);
    ns_csprng_seed(boot_seed, sizeof boot_seed);
    ns_memzero(boot_seed, sizeof boot_seed);
    bootloader_random_disable();
    (void)board_battery_init();
    ui.batt_mv = board_battery_mv();
    ui.batt_pct = board_battery_pct();
    ui.batt_state = board_battery_state(false);
    ui.sd_ok = (board_sd_mount() == ESP_OK);
    ui.imu_state = board_imu_init();
    (void)sound_fx_init();
    sound_fx_set_enabled(ui.sound_on);

    uint64_t rtc_utc = 0;
    if (clock_rtc_probe_and_load(&rtc_utc)) {
        record_epoch(rtc_utc, CLK_RTC);
    } else {
        strcpy(ui.manual_time, "2026-12-21 00:00");
    }

    if (ui.sd_ok) {
        ui.vault_exists = nsk2_file_exists(VAULT_PATH);
        ui.totp_vault_exists = false;
        ui.bak_exists = nsk2_file_exists(VAULT_BAK);
    }

    /* Boot BLE-first by default (prefer_ble_boot=1), keeping USB HID/CDC as on-demand fallback. */
    if (ui.prefer_ble_boot) {
        ui.transport = XPORT_BLE;
        if (!hid_ble_start(ui.ble_slot, on_ble_disc)) {
            ui.transport = XPORT_AIRGAP;
        }
    } else {
        ui.transport = XPORT_USB;
        usb_mode_t umode = ui.usb_pure_hid ? USB_MODE_PURE_HID : USB_MODE_HID_SYNC;
        if (!hid_usb_init(umode, on_usb_unmount)) {
            ui.transport = XPORT_AIRGAP;
        }
    }

    ui.screen = SCR_BOOT;
    ui.pose = BUDDY_SLEEPING;
    ui.boot_ms = 0;
    /* Render initial frame unconditionally to turn on ST7789 backlight (GPIO 38) */
    for (int y = 0; y < SCREEN_H; y += STRIPE_H) {
        ui_paint(&ui, y, s_stripe);
        (void)display_stripe(y, s_stripe);
    }
    s_boot_us = esp_timer_get_time();
    s_last_input_us = s_boot_us;
    int64_t prev_us = s_boot_us;
    int64_t last_stat_us = 0;
    bool prev_usb_pwr = is_usb_power_connected();
    bool ota_marked = false;
    sound_fx_play(SFX_BOOT); /* starts locked to boot_ms = 0 */

    for (;;) {
        int64_t now = esp_timer_get_time();
        uint32_t dt = (uint32_t)((now - prev_us) / 1000LL);
        if (dt > 200) dt = 40;
        prev_us = now;

        ui.ms = (uint32_t)((now - s_boot_us) / 1000LL);
        ui.pose_ms += dt;

        if (ui.screen == SCR_BOOT) {
            ui.boot_ms = ui.ms;
            if (ui.boot_ms >= 2180 || ui.reduced_motion) {
                ui.screen = (ui.sd_ok && !ui.vault_exists) ? SCR_SETUP : SCR_LOCK;
            }
        }

        if (ui.backoff_ms > 0) {
            ui.backoff_ms = dt >= ui.backoff_ms ? 0 : (ui.backoff_ms - dt);
        }
        if (s_notice_until_us && now >= s_notice_until_us) {
            s_notice_until_us = 0;
            ui.notice[0] = '\0';
        }
        if (s_esc_down_us && (now - s_esc_down_us) > 800000LL) {
            s_esc_down_us = 0;
            if (s_main_unlocked) lock_and_wipe("LOCKED");
        }
        if (ui.screen == SCR_REVEAL_QR) {
            if (now >= s_reveal_until_us) {
                ns_memzero(&s_qr, sizeof s_qr);
                ui.qr = NULL;
                ui.screen = SCR_DETAIL;
            } else {
                ui.reveal_rem_sec = (uint8_t)((s_reveal_until_us - now + 999999LL) / 1000000LL);
            }
        }
        if (s_main_unlocked && !ui.pin_lock_active && ui.lock_timeout_sec > 0) {
            int elapsed_s = (int)((now - s_last_input_us) / 1000000LL);
            ui.lock_rem_sec = (int)ui.lock_timeout_sec - elapsed_s;
            if (ui.lock_rem_sec <= 0) {
                if (ui.has_quick_pin && !ui.portal_active) {
                    /* Soft RAM lock with session Quick-PIN (cold wiped after 15m or reboot) */
                    ns_memzero(ui.input_buf, sizeof ui.input_buf);
                    ui.pin_lock_active = true;
                    ui.pin_fails = 0;
                    ui.armed = ARM_NONE;
                    ui.screen = SCR_LOCK;
                    s_pin_lock_us = now;
                    sound_fx_play(SFX_LOCK);
                    toast("PIN LOCKED (RAM)");
                } else {
                    lock_and_wipe("AUTO-LOCKED");
                }
            }
        }
        if (ui.pin_lock_active && s_pin_lock_us && (now - s_pin_lock_us) > 900000000LL) {
            lock_and_wipe("PIN EXPIRED: WIPED");
        }
        if (s_force_lock) lock_and_wipe("HOST DISCONNECTED");
        if (s_main_unlocked && ui.imu_lock_on && board_imu_drop_or_shake()) {
            lock_and_wipe("IMU LOCK TRIGGERED");
        }

        s_editing_text = (ui.screen == SCR_LOCK ||
                          (ui.screen == SCR_SETUP && ui.setup_step >= 1) ||
                          ui.screen == SCR_ADD_EDIT ||
                          ui.screen == SCR_RESET_VAULT ||
                          (ui.screen == SCR_CLOCK_SYNC && ui.clk_cursor == 2));
        ns_key_set_nav(!s_editing_text);

        key_event_t kev;
        for (int i = 0; i < 8 && keyboard_poll(&kev); ++i) handle_key(&kev);
        if (ui.transport == XPORT_USB) handle_cdc();
        if (ui.portal_active) {
            ble_portal_tick();
            ble_portal_info_t pi;
            ble_portal_get_info(&pi);
            ui.portal_active = pi.active;
            ui.portal_sub = pi.subscribed;
            ui.portal_mtu = pi.mtu;
            strncpy(ui.portal_pin, pi.pin, sizeof ui.portal_pin - 1);
            ui.portal_rem_sec = pi.rem_sec;
            ui.portal_authed = pi.client_authed;
            strncpy(ui.portal_diag, pi.diag, sizeof ui.portal_diag - 1);
            ui.portal_diag[sizeof ui.portal_diag - 1] = '\0';
            s_last_input_us = now; /* don't auto-lock while entering/bulk-uploading credentials */
        }

        if (ui.transport == XPORT_BLE) {
            ble_hid_status_t bs;
            hid_ble_get_status(&bs);
            ui.ble_connected = bs.connected;
            ui.ble_encrypted = bs.encrypted;
            ui.ble_authenticated = bs.authenticated;
            ui.ble_subscribed = bs.subscribed;
            ui.ble_pairing = bs.pairing;
            ui.ble_passkey = bs.passkey;
            ui.ble_last_rc = bs.last_rc;
            for (int i = 0; i < 3; ++i) ui.ble_slot_bonded[i] = bs.slot_bonded[i];
            strncpy(ui.ble_name, bs.adv_name, sizeof ui.ble_name - 1);
            ui.ble_name[sizeof ui.ble_name - 1] = '\0';
            uint64_t cts_utc = 0;
            if (hid_ble_poll_time_sync(&cts_utc) &&
                (ui.clk_src == CLK_UNSET || ui.clk_src == CLK_BLE)) {
                record_epoch(cts_utc, CLK_BLE);
                (void)clock_rtc_save(cts_utc);
                toast("BT CLOCK SYNCED");
            }
        }
        ui.usb_mounted = hid_usb_mounted();
        ui.usb_suspended = hid_usb_suspended();
        if (ui.clk_src != CLK_UNSET) ui.utc_epoch = current_utc();

        bool usb_pwr = is_usb_power_connected();
        if (usb_pwr != prev_usb_pwr || (now - last_stat_us) > 2000000LL) {
            prev_usb_pwr = usb_pwr;
            last_stat_us = now;
            ui.batt_mv = board_battery_mv();
            ui.batt_pct = board_battery_pct();
            ui.batt_state = board_battery_state(usb_pwr);
            ui.free_heap = esp_get_free_heap_size();
            if (ui.batt_pct >= 0 && ui.transport == XPORT_BLE) hid_ble_set_battery((uint8_t)ui.batt_pct);
        }

        if (!display_is_blackout() && ui.screen_timeout_sec > 0 &&
            ui.screen != SCR_BOOT && !ui.portal_active && !ui.ble_pairing && !ui.typing_active) {
            int idle_s = (int)((now - s_last_input_us) / 1000000LL);
            if (idle_s >= (int)ui.screen_timeout_sec) {
                (void)display_blackout();
            }
        }

        if (!display_is_blackout()) {
            paint_frame_now();
        }
        update_led();

        if (!ota_marked && (now - s_boot_us) > 3500000LL) {
            (void)esp_ota_mark_app_valid_cancel_rollback();
            ota_marked = true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
