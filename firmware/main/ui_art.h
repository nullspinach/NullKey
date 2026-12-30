#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "board.h"
#include "buddy.h"
#include "crypto_vault.h"
#include "qrcode_min.h"

#define NK_PALETTE_COUNT 100
#define NK_SKIN_COUNT 6

typedef enum {
    SCR_BOOT = 0,
    SCR_LOCK,
    SCR_SETUP,
    SCR_HOME,
    SCR_HUB,
    SCR_DETAIL,
    SCR_TOTP_WALL,
    SCR_LINK_PICK,
    SCR_ADD_EDIT,
    SCR_REVEAL_QR,
    SCR_TRANSPORT,
    SCR_CLOCK_SYNC,
    SCR_MENU,
    SCR_COLORS,
    SCR_FACES,
    SCR_BLE_PORTAL,
    SCR_GUIDE,
    SCR_RESET_VAULT,
} nk_screen_t;

typedef enum {
    XPORT_USB = 0,
    XPORT_BLE = 1,
    XPORT_AIRGAP = 2,
} nk_transport_t;

typedef enum {
    CLK_UNSET = 0,
    CLK_RTC,
    CLK_USB,
    CLK_BLE,
    CLK_TLS,
    CLK_MANUAL,
} nk_clk_src_t;

typedef enum {
    ARM_NONE = 0,
    ARM_USER = 1,
    ARM_PASS = 2,
    ARM_FULL = 3,
    ARM_TOTP = 4,
    ARM_NOTE = 5,
} nk_arm_t;

typedef struct {
    nk_screen_t screen;
    uint32_t ms;              /* monotonic animation clock */
    uint32_t boot_ms;         /* 0..2200 for Key-Turn */
    bool reduced_motion;

    /* Preferences */
    uint8_t theme;            /* 0..99 */
    uint8_t theme_choice;     /* cursor inside SCR_COLORS */
    uint8_t lock_skin;        /* 0..5 */
    uint8_t layout;           /* 0=US,1=UK,2=DE,3=FR,4=ES */
    uint8_t cadence_ms;       /* 5, 12, 25, 40 */
    uint8_t lock_timeout_sec; /* 30, 60, 120, 255 */
    uint8_t screen_timeout_sec; /* 0=OFF, 15, 30, 60, 120 */
    uint8_t led_mode;         /* 0=OFF, 1=DIM, 2=STATUS */
    bool sound_on;
    bool hide_pass_len;
    bool imu_lock_on;

    /* Hardware status */
    bool sd_ok;
    bool vault_exists;
    bool totp_vault_exists;
    bool vault_corrupt;
    bool bak_exists;
    bool rollback_warn;
    bool clock_rollback_warn;
    int batt_pct;             /* 0..100 or -1 */
    int batt_mv;              /* filtered mV or -1 */
    batt_state_t batt_state;  /* DISCHARGING / CHARGING / FULL */
    imu_state_t imu_state;
    uint32_t free_heap;
    const char *ota_slot;

    /* Transport & BLE */
    nk_transport_t transport;
    bool prefer_ble_boot;
    bool usb_mounted;
    bool usb_suspended;
    bool usb_pure_hid;
    bool ble_connected;
    bool ble_encrypted;
    bool ble_authenticated;
    bool ble_subscribed;
    bool ble_pairing;
    int ble_last_rc;
    uint32_t ble_passkey;     /* 6-digit passkey during MITM pairing */
    uint8_t ble_slot;         /* 0..2 */
    bool ble_slot_bonded[3];
    bool forget_confirm;
    char ble_name[20];

    /* Clock & 2FA */
    nk_clk_src_t clk_src;
    uint64_t utc_epoch;
    int16_t tz_offset_min;
    int32_t clk_nudge_sec;
    bool portal_mode_boot;

    /* Lock / Setup state */
    bool unlocking_totp_vault;
    bool peek_pass;
    bool verifying;
    bool pin_lock_active;     /* soft RAM lock gated by session Quick-PIN */
    bool has_quick_pin;
    uint8_t pin_fails;
    char input_buf[96];
    uint8_t fail_count;
    uint32_t backoff_ms;
    uint32_t backoff_total_ms;
    bool setup_split_mode;
    uint8_t setup_step;       /* 0=welcome,1=pass1,2=conf1,3=pass2,4=conf2,5=pin */
    uint8_t setup_kdf_choice; /* 0=50K (~2s), 1=100K (~4s), 2=150K (~6s) */
    uint8_t home_sel;         /* 0=PASSWORDS, 1=2FA AUTH */
    uint8_t guide_page;       /* 0..2 quick-guide cards */
    bool setup_from_menu;
    char setup_preview[96];
    unsigned setup_bits;

    /* Vault Hub / Search / Filter (zero-copy view across Pass 1 + Pass 2 vaults) */
    const vault_data_t *vault;
    const vault_data_t *totp_vault;
    uint8_t cat_filter;       /* 0=ALL, 1=PWD, 2=FAV, 3=NOTE */
    char query[32];
    int hits[VAULT_MAX_ENTRIES];
    int hit_count;
    int sel;
    int totp_sel;
    int link_totp_idx;        /* entry index in s_totp_vault being linked */
    int link_sel;             /* 0=UNLINK, 1..count = account index + 1 */
    int detail_idx;
    bool detail_is_totp;      /* true = opened from 2FA AUTH menu */
    bool del_confirm;
    int lock_rem_sec;

    /* Armed Auto-Type */
    nk_arm_t armed;
    bool typing_active;
    uint8_t typing_pct;
    bool waiting_fresh_totp;

    /* Reveal / QR */
    bool qr_mode;
    uint8_t reveal_rem_sec;
    const qr_code_t *qr;

    /* Add / Edit Entry */
    int edit_idx;             /* -1 = new */
    bool edit_is_totp;        /* true = editing inside Pass 2 (2FA vault) */
    int edit_field;           /* accounts: 0..8, 2FA: 0..6 */
    vault_entry_t draft;

    /* Clock Sync screen */
    int clk_cursor;           /* 0=RTC,1=USB,2=MANUAL,3=WIFI */
    char manual_time[20];     /* "YYYY-MM-DD HH:MM" */

    /* Opt-in BLE GATT Sync Portal (zero cable, Wi-Fi stays alive!) */
    bool portal_active;
    bool portal_sub;
    uint16_t portal_mtu;
    char portal_pin[8];
    uint32_t portal_rem_sec;
    bool portal_authed;
    char portal_diag[40];

    /* Menu / Faces / Toast */
    int menu_sel;
    buddy_pose_t pose;
    uint32_t pose_ms;
    char notice[40];
    uint32_t notice_ms;
} nk_ui_t;

const char *nk_palette_name(int id);
const char *nk_palette_family(int id);
const char *nk_skin_name(int id);
const char *nk_layout_code(int id);
const char *nk_clk_name(nk_clk_src_t src);
void nk_theme_rgb(int id, uint8_t *r, uint8_t *g, uint8_t *b);

/* Pure striped 240x135 renderer (called 5 times per frame for stripe_y = 0,27,54,81,108) */
void ui_paint(const nk_ui_t *v, int stripe_y, uint16_t pixels[SCREEN_W * STRIPE_H]);
