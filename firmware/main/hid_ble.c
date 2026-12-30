#include "hid_ble.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "clock_sync.h"
#include "crypto_vault.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_att.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs_id.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "nimble/ble.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "store/config/ble_store_config.h"

/* Standard Bluetooth SIG 16-bit UUIDs */
#define UUID_SVC_DIS          0x180A
#define UUID_SVC_BAS          0x180F
#define UUID_SVC_HIDS         0x1812
#define UUID_SVC_CTS          0x1805

#define UUID_CHR_MODEL        0x2A24
#define UUID_CHR_SERIAL       0x2A25
#define UUID_CHR_MFG          0x2A29
#define UUID_CHR_PNP_ID       0x2A50
#define UUID_CHR_BATT_LEVEL   0x2A19
#define UUID_CHR_CURR_TIME    0x2A2B
#define UUID_CHR_LOCAL_TIME   0x2A0F

#define UUID_CHR_HID_INFO     0x2A4A
#define UUID_CHR_REPORT_MAP   0x2A4B
#define UUID_CHR_HID_CTRL_PT  0x2A4C
#define UUID_CHR_REPORT       0x2A4D
#define UUID_CHR_PROTO_MODE   0x2A4E
#define UUID_CHR_BOOT_KBD_IN  0x2A22
#define UUID_CHR_BOOT_KBD_OUT 0x2A32

#define UUID_DSC_EXT_RPT_REF  0x2907
#define UUID_DSC_RPT_REF      0x2908

#define HID_APPEARANCE_KBD    0x03C1

#define AUTH_R (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN)
#define AUTH_W (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN)
#define AUTH_WNR (BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN)
#define AUTH_DSC_R (BLE_ATT_F_READ | BLE_ATT_F_READ_ENC | BLE_ATT_F_READ_AUTHEN)

/* Standard Boot-compatible Keyboard Report Map with Report ID 1 + LED Output report */
static const uint8_t KBD_REPORT_MAP[] = {
    0x05, 0x01, /* Usage Page (Generic Desktop Ctrls) */
    0x09, 0x06, /* Usage (Keyboard) */
    0xA1, 0x01, /* Collection (Application) */
    0x85, 0x01, /*   Report ID (1) */
    0x05, 0x07, /*   Usage Page (Kbrd/Keypad) */
    0x19, 0xE0, /*   Usage Minimum (0xE0) */
    0x29, 0xE7, /*   Usage Maximum (0xE7) */
    0x15, 0x00, /*   Logical Minimum (0) */
    0x25, 0x01, /*   Logical Maximum (1) */
    0x75, 0x01, /*   Report Size (1) */
    0x95, 0x08, /*   Report Count (8) */
    0x81, 0x02, /*   Input (Data,Var,Abs) - Modifier byte */
    0x95, 0x01, /*   Report Count (1) */
    0x75, 0x08, /*   Report Size (8) */
    0x81, 0x03, /*   Input (Const,Var,Abs) - Reserved byte */
    0x95, 0x05, /*   Report Count (5) */
    0x75, 0x01, /*   Report Size (1) */
    0x05, 0x08, /*   Usage Page (LEDs) */
    0x19, 0x01, /*   Usage Minimum (Num Lock) */
    0x29, 0x05, /*   Usage Maximum (Kana) */
    0x91, 0x02, /*   Output (Data,Var,Abs) - LED state */
    0x95, 0x01, /*   Report Count (1) */
    0x75, 0x03, /*   Report Size (3) */
    0x91, 0x03, /*   Output (Const,Var,Abs) - LED padding */
    0x95, 0x06, /*   Report Count (6) */
    0x75, 0x08, /*   Report Size (8) */
    0x15, 0x00, /*   Logical Minimum (0) */
    0x25, 0xFF, /*   Logical Maximum (255) */
    0x05, 0x07, /*   Usage Page (Kbrd/Keypad) */
    0x19, 0x00, /*   Usage Minimum (0x00) */
    0x29, 0xFF, /*   Usage Maximum (0xFF) */
    0x81, 0x00, /*   Input (Data,Array,Abs) - 6 keycodes */
    0xC0,       /* End Collection */

    /* Collection 2: Consumer Control (Report ID 2) — iOS touch keyboard toggle (0x01AE) */
    0x05, 0x0C,       /* Usage Page (Consumer) */
    0x09, 0x01,       /* Usage (Consumer Control) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, 0x02,       /*   Report ID (2) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x01,       /*   Report Count (1) */
    0x0A, 0xAE, 0x01, /*   Usage (AL Keyboard Layout, 0x01AE) */
    0x81, 0x02,       /*   Input (Data,Var,Abs) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x07,       /*   Report Count (7) */
    0x81, 0x03,       /*   Input (Const,Var,Abs) - pad to 1 byte */
    0xC0              /* End Collection */
};

static const uint8_t DIS_MFG[]    = "NullSpinach";
static const uint8_t DIS_MODEL[]  = "NullKey-Adv";
static const uint8_t DIS_SERIAL[] = "NSK2-0001";
/* Exact 7-byte HOGP PnP ID: USB VID source (0x02), VID 0x303A, PID 0x4002, Ver 0x0100 */
static const uint8_t DIS_PNP_ID[7] = { 0x02, 0x3A, 0x30, 0x02, 0x40, 0x00, 0x01 };
/* HID Info: bcdHID 1.11, country 0, RemoteWake (0x01) | NormallyConnectable (0x02) */
static const uint8_t HID_INFO[4] = { 0x11, 0x01, 0x00, 0x03 };
/* External Report Reference points to Battery Level characteristic UUID (0x2A19) */
static const uint8_t EXT_RPT_REF_BATT[2] = { 0x19, 0x2A };
static const uint8_t RPT_REF_IN[2]   = { 0x01, 0x01 }; /* Report ID 1, Input */
static const uint8_t RPT_REF_OUT[2]  = { 0x01, 0x02 }; /* Report ID 1, Output */
static const uint8_t RPT_REF_CONS[2] = { 0x02, 0x01 }; /* Report ID 2, Input (Consumer) */

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

static char s_adv_name[20];
static volatile bool s_running;
static volatile bool s_task_exited = true;
static volatile bool s_connected;
static volatile bool s_encrypted;
static volatile bool s_authenticated;
static volatile bool s_bonded;
static volatile bool s_key16_ok;
static volatile bool s_in_sub;
static volatile bool s_in_sub_req;
static volatile bool s_boot_sub;
static volatile bool s_boot_sub_req;
static volatile bool s_cons_sub;
static volatile bool s_cons_sub_req;
static volatile bool s_batt_sub;
static volatile bool s_pairing;
static volatile bool s_allow_repair;
static volatile uint32_t s_passkey;
static volatile uint8_t s_slot;
static volatile uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static volatile int s_last_rc;

static uint8_t s_own_addr_type = BLE_OWN_ADDR_PUBLIC;
static uint8_t s_batt_pct = 100;
static uint8_t s_proto_mode = 1; /* 1 = Report, 0 = Boot */
static uint8_t s_ctrl_pt = 1;    /* 1 = Exit Suspend */
static uint8_t s_in_rpt[8];
static uint8_t s_out_rpt;
static uint8_t s_cons_in_rpt;
static uint8_t s_boot_in_rpt[8];
static uint8_t s_boot_out_rpt;

/* Custom NullKey Sync Service (128-bit UUID, little-endian for NimBLE):
 * SVC:    7a9e0001-4b2c-4f8d-9c31-6e5a8d10b4c7
 * CMD_RX: 7a9e0002-4b2c-4f8d-9c31-6e5a8d10b4c7
 * RSP_TX: 7a9e0003-4b2c-4f8d-9c31-6e5a8d10b4c7
 * INFO:   7a9e0004-4b2c-4f8d-9c31-6e5a8d10b4c7 */
static const ble_uuid128_t UUID_SVC_NKSYNC =
    BLE_UUID128_INIT(0xc7, 0xb4, 0x10, 0x8d, 0x5a, 0x6e, 0x31, 0x9c,
                     0x8d, 0x4f, 0x2c, 0x4b, 0x01, 0x00, 0x9e, 0x7a);
static const ble_uuid128_t UUID_CHR_NKSYNC_RX =
    BLE_UUID128_INIT(0xc7, 0xb4, 0x10, 0x8d, 0x5a, 0x6e, 0x31, 0x9c,
                     0x8d, 0x4f, 0x2c, 0x4b, 0x02, 0x00, 0x9e, 0x7a);
static const ble_uuid128_t UUID_CHR_NKSYNC_TX =
    BLE_UUID128_INIT(0xc7, 0xb4, 0x10, 0x8d, 0x5a, 0x6e, 0x31, 0x9c,
                     0x8d, 0x4f, 0x2c, 0x4b, 0x03, 0x00, 0x9e, 0x7a);
static const ble_uuid128_t UUID_CHR_NKSYNC_INFO =
    BLE_UUID128_INIT(0xc7, 0xb4, 0x10, 0x8d, 0x5a, 0x6e, 0x31, 0x9c,
                     0x8d, 0x4f, 0x2c, 0x4b, 0x04, 0x00, 0x9e, 0x7a);

static volatile bool s_sync_active;
static volatile bool s_synced;
static volatile bool s_sync_sub;
static volatile bool s_sync_sub_req;
static volatile uint16_t s_att_mtu = 23;
static uint16_t s_sync_tx_handle;
static volatile hid_ble_sync_rx_cb_t s_sync_rx;

static uint16_t s_batt_handle;
static uint16_t s_kbd_in_handle;
static uint16_t s_kbd_out_handle;
static uint16_t s_cons_in_handle;
static uint16_t s_boot_in_handle;
static uint16_t s_boot_out_handle;

typedef enum {
    CTS_IDLE = 0,
    CTS_WAIT,
    CTS_DISC_SVC,
    CTS_DISC_LTI,
    CTS_DISC_CT,
    CTS_READ_LTI,
    CTS_READ_CT,
    CTS_DONE,
} cts_state_t;

static volatile cts_state_t s_cts_state;
static volatile uint32_t s_cts_gen;
static volatile int64_t s_cts_due_us;
static volatile bool s_cts_ready;
static volatile uint64_t s_cts_utc;
static uint16_t s_cts_start_h;
static uint16_t s_cts_end_h;
static uint16_t s_cts_lti_h;
static uint16_t s_cts_ct_h;
static uint8_t s_cts_lti[2];
static uint8_t s_cts_lti_len;
static const ble_uuid16_t s_cts_svc_uuid = BLE_UUID16_INIT(UUID_SVC_CTS);
static const ble_uuid16_t s_cts_lti_uuid = BLE_UUID16_INIT(UUID_CHR_LOCAL_TIME);
static const ble_uuid16_t s_cts_ct_uuid  = BLE_UUID16_INIT(UUID_CHR_CURR_TIME);

static volatile hid_ble_disc_cb_t s_on_disc;
static ble_uuid16_t s_hid_uuid = BLE_UUID16_INIT(UUID_SVC_HIDS);

extern void ble_store_config_init(void);

static int gap_event_cb(struct ble_gap_event *ev, void *arg);

static void cts_reset_locked(void)
{
    ++s_cts_gen;
    s_cts_state = CTS_IDLE;
    s_cts_due_us = 0;
    s_cts_ready = false;
    s_cts_utc = 0;
    s_cts_start_h = 0;
    s_cts_end_h = 0;
    s_cts_lti_h = 0;
    s_cts_ct_h = 0;
    s_cts_lti[0] = 0;
    s_cts_lti[1] = 0;
    s_cts_lti_len = 0;
}

static int cts_read_cb(uint16_t conn, const struct ble_gatt_error *error,
                       struct ble_gatt_attr *attr, void *arg)
{
    uint32_t gen = (uint32_t)(uintptr_t)arg;
    if (gen != s_cts_gen || conn != s_conn_handle) return 0;
    if (!error || error->status != 0 || !attr || !attr->om) {
        s_cts_state = CTS_DONE;
        return 0;
    }
    if (s_cts_state == CTS_READ_LTI) {
        uint16_t olen = 0;
        uint8_t lti[2] = {0};
        if (ble_hs_mbuf_to_flat(attr->om, lti, sizeof lti, &olen) != 0 || olen < 2) {
            s_cts_state = CTS_DONE;
            return 0;
        }
        int8_t tz_q = (int8_t)lti[0];
        uint8_t dst_q = lti[1];
        if (tz_q < -48 || tz_q > 56 || (dst_q != 0 && dst_q != 2 && dst_q != 4 && dst_q != 8)) {
            s_cts_state = CTS_DONE;
            return 0;
        }
        s_cts_lti[0] = lti[0];
        s_cts_lti[1] = lti[1];
        s_cts_lti_len = 2;
        s_cts_state = CTS_READ_CT;
        if (ble_gattc_read(conn, s_cts_ct_h, cts_read_cb, arg) != 0) s_cts_state = CTS_DONE;
        return 0;
    }
    if (s_cts_state == CTS_READ_CT) {
        uint16_t olen = 0;
        uint8_t ct[10] = {0};
        if (ble_hs_mbuf_to_flat(attr->om, ct, sizeof ct, &olen) == 0 && olen >= 7) {
            uint64_t utc = 0;
            if (clock_parse_cts_utc(ct, olen, s_cts_lti, s_cts_lti_len, &utc)) {
                portENTER_CRITICAL(&s_lock);
                if (gen == s_cts_gen && conn == s_conn_handle) {
                    s_cts_utc = utc;
                    s_cts_ready = true;
                }
                portEXIT_CRITICAL(&s_lock);
            }
        }
        s_cts_state = CTS_DONE;
        return 0;
    }
    return 0;
}

static int cts_chr_cb(uint16_t conn, const struct ble_gatt_error *error,
                      const struct ble_gatt_chr *chr, void *arg)
{
    uint32_t gen = (uint32_t)(uintptr_t)arg;
    if (gen != s_cts_gen || conn != s_conn_handle || !error) return 0;
    if (error->status == 0 && chr) {
        if (s_cts_state == CTS_DISC_LTI) s_cts_lti_h = chr->val_handle;
        else if (s_cts_state == CTS_DISC_CT) s_cts_ct_h = chr->val_handle;
        return 0;
    }
    if (error->status == BLE_HS_EDONE) {
        if (s_cts_state == CTS_DISC_LTI && s_cts_lti_h) {
            s_cts_state = CTS_DISC_CT;
            if (ble_gattc_disc_chrs_by_uuid(conn, s_cts_start_h, s_cts_end_h,
                                            &s_cts_ct_uuid.u, cts_chr_cb, arg) != 0) {
                s_cts_state = CTS_DONE;
            }
        } else if (s_cts_state == CTS_DISC_CT && s_cts_ct_h) {
            s_cts_state = CTS_READ_LTI;
            if (ble_gattc_read(conn, s_cts_lti_h, cts_read_cb, arg) != 0) s_cts_state = CTS_DONE;
        } else {
            s_cts_state = CTS_DONE;
        }
        return 0;
    }
    s_cts_state = CTS_DONE;
    return 0;
}

static int cts_svc_cb(uint16_t conn, const struct ble_gatt_error *error,
                      const struct ble_gatt_svc *service, void *arg)
{
    uint32_t gen = (uint32_t)(uintptr_t)arg;
    if (gen != s_cts_gen || conn != s_conn_handle || !error) return 0;
    if (error->status == 0 && service) {
        s_cts_start_h = service->start_handle;
        s_cts_end_h = service->end_handle;
        return 0;
    }
    if (error->status == BLE_HS_EDONE && s_cts_start_h && s_cts_end_h && s_cts_start_h <= s_cts_end_h) {
        s_cts_state = CTS_DISC_LTI;
        if (ble_gattc_disc_chrs_by_uuid(conn, s_cts_start_h, s_cts_end_h,
                                        &s_cts_lti_uuid.u, cts_chr_cb, arg) != 0) {
            s_cts_state = CTS_DONE;
        }
        return 0;
    }
    s_cts_state = CTS_DONE;
    return 0;
}

static uint32_t gen_passkey(void)
{
    uint32_t r = 0;
    ns_csprng((uint8_t *)&r, sizeof r);
    return 100000u + (r % 900000u);
}

static bool conn_is_strict_sec(uint16_t handle, struct ble_gap_conn_desc *out_desc)
{
    struct ble_gap_conn_desc d;
    if (ble_gap_conn_find(handle, &d) != 0) return false;
    if (out_desc) *out_desc = d;
    return d.sec_state.encrypted != 0 &&
           d.sec_state.authenticated != 0 &&
           d.sec_state.bonded != 0 &&
           d.sec_state.key_size == 16;
}

static int append_bytes(struct os_mbuf *om, const void *src, uint16_t len)
{
    return os_mbuf_append(om, src, len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int read_u8_write(struct os_mbuf *om, uint8_t *dst, bool zero_one_only)
{
    uint16_t olen = OS_MBUF_PKTLEN(om);
    if (olen != 1) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    uint8_t v = 0;
    if (ble_hs_mbuf_to_flat(om, &v, 1, NULL) != 0) return BLE_ATT_ERR_UNLIKELY;
    if (zero_one_only && v > 1) return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
    *dst = v;
    return 0;
}

static int dis_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    uint16_t u = ble_uuid_u16(ctxt->chr->uuid);
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    switch (u) {
    case UUID_CHR_MFG:    return append_bytes(ctxt->om, DIS_MFG, (uint16_t)(sizeof(DIS_MFG) - 1));
    case UUID_CHR_MODEL:  return append_bytes(ctxt->om, DIS_MODEL, (uint16_t)(sizeof(DIS_MODEL) - 1));
    case UUID_CHR_SERIAL: return append_bytes(ctxt->om, DIS_SERIAL, (uint16_t)(sizeof(DIS_SERIAL) - 1));
    case UUID_CHR_PNP_ID: return append_bytes(ctxt->om, DIS_PNP_ID, sizeof DIS_PNP_ID);
    default: return BLE_ATT_ERR_UNLIKELY;
    }
}

static int bas_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    uint8_t pct = s_batt_pct;
    return append_bytes(ctxt->om, &pct, 1);
}

static int hids_dsc_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_DSC) return BLE_ATT_ERR_UNLIKELY;
    return append_bytes(ctxt->om, arg, 2);
}

static int hids_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)arg;
    uint16_t u = ble_uuid_u16(ctxt->chr->uuid);
    if (u == UUID_CHR_HID_INFO && ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        return append_bytes(ctxt->om, HID_INFO, sizeof HID_INFO);
    }
    if (u == UUID_CHR_REPORT_MAP && ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        return append_bytes(ctxt->om, KBD_REPORT_MAP, sizeof KBD_REPORT_MAP);
    }
    if (u == UUID_CHR_PROTO_MODE) {
        if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) return append_bytes(ctxt->om, &s_proto_mode, 1);
        if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) return read_u8_write(ctxt->om, &s_proto_mode, true);
    }
    if (u == UUID_CHR_HID_CTRL_PT && ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return read_u8_write(ctxt->om, &s_ctrl_pt, true);
    }
    if (u == UUID_CHR_REPORT) {
        if (attr == s_kbd_in_handle && ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
            return append_bytes(ctxt->om, s_in_rpt, sizeof s_in_rpt);
        }
        if (attr == s_cons_in_handle && ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
            return append_bytes(ctxt->om, &s_cons_in_rpt, 1);
        }
        if (attr == s_kbd_out_handle) {
            if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) return append_bytes(ctxt->om, &s_out_rpt, 1);
            if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) return read_u8_write(ctxt->om, &s_out_rpt, false);
        }
    }
    if (u == UUID_CHR_BOOT_KBD_IN && ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        return append_bytes(ctxt->om, s_boot_in_rpt, sizeof s_boot_in_rpt);
    }
    if (u == UUID_CHR_BOOT_KBD_OUT) {
        if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) return append_bytes(ctxt->om, &s_boot_out_rpt, 1);
        if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) return read_u8_write(ctxt->om, &s_boot_out_rpt, false);
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_dsc_def s_rmap_dsc[] = {
    {
        .uuid = BLE_UUID16_DECLARE(UUID_DSC_EXT_RPT_REF),
        .att_flags = AUTH_DSC_R,
        .access_cb = hids_dsc_access,
        .arg = (void *)EXT_RPT_REF_BATT,
    },
    { 0 }
};

static const struct ble_gatt_dsc_def s_rpt_in_dsc[] = {
    {
        .uuid = BLE_UUID16_DECLARE(UUID_DSC_RPT_REF),
        .att_flags = AUTH_DSC_R,
        .access_cb = hids_dsc_access,
        .arg = (void *)RPT_REF_IN,
    },
    { 0 }
};

static const struct ble_gatt_dsc_def s_rpt_out_dsc[] = {
    {
        .uuid = BLE_UUID16_DECLARE(UUID_DSC_RPT_REF),
        .att_flags = AUTH_DSC_R,
        .access_cb = hids_dsc_access,
        .arg = (void *)RPT_REF_OUT,
    },
    { 0 }
};

static const struct ble_gatt_dsc_def s_rpt_cons_dsc[] = {
    {
        .uuid = BLE_UUID16_DECLARE(UUID_DSC_RPT_REF),
        .att_flags = AUTH_DSC_R,
        .access_cb = hids_dsc_access,
        .arg = (void *)RPT_REF_CONS,
    },
    { 0 }
};

static int nksync_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)attr; (void)arg;
    if (ble_uuid_cmp(ctxt->chr->uuid, &UUID_CHR_NKSYNC_INFO.u) == 0 &&
        ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        uint16_t mtu = s_att_mtu >= 23 ? s_att_mtu : 23;
        uint16_t chunk = (mtu - 3u > 244u ? 244u : mtu - 3u);
        if (chunk > 4u) chunk -= 4u;
        uint8_t info[6] = {
            1, s_sync_active ? 1 : 0,
            (uint8_t)(chunk & 0xFFu), (uint8_t)(chunk >> 8),
            0, 0
        };
        return append_bytes(ctxt->om, info, sizeof info);
    }
    if (ble_uuid_cmp(ctxt->chr->uuid, &UUID_CHR_NKSYNC_RX.u) == 0 &&
        ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        if (!s_sync_active || !conn_is_strict_sec(conn, NULL)) {
            return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
        }
        uint16_t olen = OS_MBUF_PKTLEN(ctxt->om);
        if (olen < 4 || olen > 256) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        uint8_t buf[256];
        if (ble_hs_mbuf_to_flat(ctxt->om, buf, olen, NULL) != 0) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        hid_ble_sync_rx_cb_t cb = s_sync_rx;
        if (cb) cb(buf, olen);
        ns_memzero(buf, olen);
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(UUID_SVC_DIS),
        .characteristics = (struct ble_gatt_chr_def[]) {
            { .uuid = BLE_UUID16_DECLARE(UUID_CHR_MFG),    .access_cb = dis_access, .flags = BLE_GATT_CHR_F_READ },
            { .uuid = BLE_UUID16_DECLARE(UUID_CHR_MODEL),  .access_cb = dis_access, .flags = BLE_GATT_CHR_F_READ },
            { .uuid = BLE_UUID16_DECLARE(UUID_CHR_SERIAL), .access_cb = dis_access, .flags = BLE_GATT_CHR_F_READ },
            { .uuid = BLE_UUID16_DECLARE(UUID_CHR_PNP_ID), .access_cb = dis_access, .flags = BLE_GATT_CHR_F_READ },
            { 0 }
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(UUID_SVC_BAS),
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = BLE_UUID16_DECLARE(UUID_CHR_BATT_LEVEL),
                .access_cb = bas_access,
                .val_handle = &s_batt_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            { 0 }
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(UUID_SVC_HIDS),
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = BLE_UUID16_DECLARE(UUID_CHR_HID_INFO),
                .access_cb = hids_access,
                .flags = AUTH_R,
            },
            {
                .uuid = BLE_UUID16_DECLARE(UUID_CHR_PROTO_MODE),
                .access_cb = hids_access,
                .flags = AUTH_R | AUTH_WNR,
            },
            {
                .uuid = BLE_UUID16_DECLARE(UUID_CHR_REPORT_MAP),
                .access_cb = hids_access,
                .descriptors = (struct ble_gatt_dsc_def *)s_rmap_dsc,
                .flags = AUTH_R,
            },
            {
                .uuid = BLE_UUID16_DECLARE(UUID_CHR_REPORT),
                .access_cb = hids_access,
                .val_handle = &s_kbd_in_handle,
                .descriptors = (struct ble_gatt_dsc_def *)s_rpt_in_dsc,
                .flags = AUTH_R | BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = BLE_UUID16_DECLARE(UUID_CHR_REPORT),
                .access_cb = hids_access,
                .val_handle = &s_kbd_out_handle,
                .descriptors = (struct ble_gatt_dsc_def *)s_rpt_out_dsc,
                .flags = AUTH_R | AUTH_W | AUTH_WNR,
            },
            {
                .uuid = BLE_UUID16_DECLARE(UUID_CHR_REPORT),
                .access_cb = hids_access,
                .val_handle = &s_cons_in_handle,
                .descriptors = (struct ble_gatt_dsc_def *)s_rpt_cons_dsc,
                .flags = AUTH_R | BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = BLE_UUID16_DECLARE(UUID_CHR_BOOT_KBD_IN),
                .access_cb = hids_access,
                .val_handle = &s_boot_in_handle,
                .flags = AUTH_R | BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = BLE_UUID16_DECLARE(UUID_CHR_BOOT_KBD_OUT),
                .access_cb = hids_access,
                .val_handle = &s_boot_out_handle,
                .flags = AUTH_R | AUTH_W | AUTH_WNR,
            },
            {
                .uuid = BLE_UUID16_DECLARE(UUID_CHR_HID_CTRL_PT),
                .access_cb = hids_access,
                .flags = AUTH_WNR,
            },
            { 0 }
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &UUID_SVC_NKSYNC.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &UUID_CHR_NKSYNC_RX.u,
                .access_cb = nksync_access,
                .flags = AUTH_W | AUTH_WNR,
            },
            {
                .uuid = &UUID_CHR_NKSYNC_TX.u,
                .access_cb = nksync_access,
                .val_handle = &s_sync_tx_handle,
                .flags = BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = &UUID_CHR_NKSYNC_INFO.u,
                .access_cb = nksync_access,
                .flags = AUTH_R,
            },
            { 0 }
        },
    },
    { 0 }
};

static bool start_adv_internal(bool allow_repair)
{
    if (!s_running) return false;
    portENTER_CRITICAL(&s_lock);
    s_allow_repair = allow_repair;
    portEXIT_CRITICAL(&s_lock);

    (void)ble_svc_gap_device_name_set(s_adv_name);
    (void)ble_svc_gap_device_appearance_set(HID_APPEARANCE_KBD);

    struct ble_hs_adv_fields fields;
    memset(&fields, 0, sizeof fields);
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.appearance = HID_APPEARANCE_KBD;
    fields.appearance_is_present = 1;
    fields.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;
    fields.tx_pwr_lvl_is_present = 1;
    fields.name = (uint8_t *)s_adv_name;
    fields.name_len = (uint8_t)strlen(s_adv_name);
    fields.name_is_complete = 1;
    fields.uuids16 = &s_hid_uuid;
    fields.num_uuids16 = 1;
    fields.uuids16_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) { s_last_rc = rc; return false; }

    struct ble_hs_adv_fields rsp;
    memset(&rsp, 0, sizeof rsp);
    rsp.name = (uint8_t *)s_adv_name;
    rsp.name_len = (uint8_t)strlen(s_adv_name);
    rsp.name_is_complete = 1;
    if (s_sync_active) {
        /* 11 B name + 18 B UUID128 = 29 B <= 31 B legacy scan response limit. */
        rsp.uuids128 = &UUID_SVC_NKSYNC;
        rsp.num_uuids128 = 1;
        rsp.uuids128_is_complete = 1;
    }
    rc = ble_gap_adv_rsp_set_fields(&rsp);
    if (rc != 0) { s_last_rc = rc; return false; }

    struct ble_gap_adv_params params;
    memset(&params, 0, sizeof params);
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    params.itvl_min = BLE_GAP_ADV_ITVL_MS(30);
    params.itvl_max = BLE_GAP_ADV_ITVL_MS(50);

    (void)ble_gap_adv_stop();
    int32_t dur = s_sync_active ? BLE_HS_FOREVER : 120000;
    rc = ble_gap_adv_start(s_own_addr_type, NULL, dur, &params, gap_event_cb, NULL);
    s_last_rc = rc;
    return rc == 0;
}

static int gap_event_cb(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status == 0) {
            portENTER_CRITICAL(&s_lock);
            s_conn_handle = ev->connect.conn_handle;
            s_connected = true;
            s_encrypted = false;
            s_authenticated = false;
            s_bonded = false;
            s_key16_ok = false;
            s_in_sub = false;
            s_in_sub_req = false;
            s_boot_sub = false;
            s_boot_sub_req = false;
            s_cons_sub = false;
            s_cons_sub_req = false;
            s_batt_sub = false;
            s_sync_sub = false;
            s_sync_sub_req = false;
            s_att_mtu = 23;
            s_pairing = false;
            s_passkey = 0;
            s_proto_mode = 1;
            s_cons_in_rpt = 0;
            cts_reset_locked();
            portEXIT_CRITICAL(&s_lock);
            /* Do NOT call ble_gap_security_initiate() immediately on iOS:
             * AUTH_R/AUTH_W characteristics trigger SC+MITM pairing cleanly during discovery. */
        } else {
            s_last_rc = ev->connect.status;
            s_connected = false;
            if (s_running) (void)start_adv_internal(s_allow_repair);
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT: {
        bool was_auth = s_encrypted && s_authenticated && s_bonded;
        hid_ble_disc_cb_t disc_cb = s_on_disc;
        bool still_running = s_running;
        portENTER_CRITICAL(&s_lock);
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_connected = false;
        s_encrypted = false;
        s_authenticated = false;
        s_bonded = false;
        s_key16_ok = false;
        s_in_sub = false;
        s_in_sub_req = false;
        s_boot_sub = false;
        s_boot_sub_req = false;
        s_cons_sub = false;
        s_cons_sub_req = false;
        s_batt_sub = false;
        s_sync_sub = false;
        s_sync_sub_req = false;
        s_att_mtu = 23;
        s_pairing = false;
        s_passkey = 0;
        s_cons_in_rpt = 0;
        cts_reset_locked();
        portEXIT_CRITICAL(&s_lock);
        if (s_sync_rx) s_sync_rx(NULL, 0);
        if (still_running && was_auth && disc_cb) disc_cb();
        /* Re-advertise WITHOUT reopening s_allow_repair automatically */
        if (still_running) (void)start_adv_internal(false);
        return 0;
    }

    case BLE_GAP_EVENT_ENC_CHANGE:
        if (ev->enc_change.status == 0 && conn_is_strict_sec(ev->enc_change.conn_handle, &desc)) {
            portENTER_CRITICAL(&s_lock);
            s_encrypted = true;
            s_authenticated = true;
            s_bonded = true;
            s_key16_ok = true;
            s_in_sub = s_in_sub_req;
            s_boot_sub = s_boot_sub_req;
            s_cons_sub = s_cons_sub_req;
            s_sync_sub = s_sync_sub_req;
            s_pairing = false;
            s_allow_repair = false;
            s_passkey = 0;
            s_last_rc = 0;
            if (s_cts_state == CTS_IDLE) {
                s_cts_state = CTS_WAIT;
                s_cts_due_us = esp_timer_get_time() + 1200000LL;
            }
            portEXIT_CRITICAL(&s_lock);
            /* Request crisp HID+Sync connection interval (15-20 ms; Apple-friendly) */
            struct ble_gap_upd_params up = {
                .itvl_min = 12,
                .itvl_max = 16,
                .latency = 0,
                .supervision_timeout = 400,
                .min_ce_len = 0,
                .max_ce_len = 0,
            };
            (void)ble_gap_update_params(ev->enc_change.conn_handle, &up);
        } else {
            s_last_rc = ev->enc_change.status ? ev->enc_change.status : BLE_ERR_AUTH_FAIL;
            if (ble_gap_conn_find(ev->enc_change.conn_handle, &desc) == 0 &&
                !desc.sec_state.authenticated) {
                (void)ble_store_util_delete_peer(&desc.peer_id_addr);
            }
            (void)ble_gap_terminate(ev->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        if (s_allow_repair && ble_gap_conn_find(ev->repeat_pairing.conn_handle, &desc) == 0) {
            (void)ble_store_util_delete_peer(&desc.peer_id_addr);
            return BLE_GAP_REPEAT_PAIRING_RETRY;
        }
        return BLE_GAP_REPEAT_PAIRING_IGNORE;

    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        struct ble_sm_io pk;
        memset(&pk, 0, sizeof pk);
        if (ev->passkey.params.action == BLE_SM_IOACT_DISP) {
            uint32_t code = gen_passkey();
            portENTER_CRITICAL(&s_lock);
            s_passkey = code;
            s_pairing = true;
            portEXIT_CRITICAL(&s_lock);
            pk.action = BLE_SM_IOACT_DISP;
            pk.passkey = code;
            int rc = ble_sm_inject_io(ev->passkey.conn_handle, &pk);
            if (rc != 0) s_last_rc = rc;
            return 0;
        }
        /* Strictly reject Just Works / legacy / unexpected IO modes */
        (void)ble_gap_terminate(ev->passkey.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        return 0;
    }

    case BLE_GAP_EVENT_SUBSCRIBE: {
        bool sec_ok = conn_is_strict_sec(ev->subscribe.conn_handle, NULL);
        bool en = (ev->subscribe.cur_notify != 0);
        portENTER_CRITICAL(&s_lock);
        if (ev->subscribe.attr_handle == s_kbd_in_handle) {
            s_in_sub_req = en;
            s_in_sub = en && sec_ok;
        } else if (ev->subscribe.attr_handle == s_boot_in_handle) {
            s_boot_sub_req = en;
            s_boot_sub = en && sec_ok;
        } else if (ev->subscribe.attr_handle == s_cons_in_handle) {
            s_cons_sub_req = en;
            s_cons_sub = en && sec_ok;
        } else if (ev->subscribe.attr_handle == s_batt_handle) {
            s_batt_sub = en;
        } else if (ev->subscribe.attr_handle == s_sync_tx_handle) {
            s_sync_sub_req = en;
            s_sync_sub = en && sec_ok;
        }
        portEXIT_CRITICAL(&s_lock);
        return 0;
    }

    case BLE_GAP_EVENT_MTU:
        if (ev->mtu.channel_id == BLE_L2CAP_CID_ATT && ev->mtu.value >= 23) {
            s_att_mtu = ev->mtu.value;
        }
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (s_running && !s_connected && s_sync_active) {
            (void)start_adv_internal(s_allow_repair);
        } else if (!s_connected) {
            s_allow_repair = false;
        }
        return 0;

    default:
        return 0;
    }
}

static void on_sync(void)
{
    s_synced = true;
    int rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) s_own_addr_type = BLE_OWN_ADDR_PUBLIC;
    if (s_running) (void)start_adv_internal(true);
}

static void on_reset(int reason)
{
    s_synced = false;
    s_last_rc = reason;
}

static void nimble_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    s_task_exited = true;
    nimble_port_freertos_deinit();
}

static void refresh_bonds(bool out_slots[3])
{
    for (int i = 0; i < 3; ++i) out_slots[i] = false;
    ble_addr_t peers[3];
    int n = 0;
    if (s_running && ble_store_util_bonded_peers(peers, &n, 3) == 0) {
        for (int i = 0; i < n && i < 3; ++i) out_slots[i] = true;
    }
}

bool hid_ble_start(uint8_t slot, hid_ble_disc_cb_t on_disconnect)
{
    s_slot = slot % 3;
    s_on_disc = on_disconnect;
    snprintf(s_adv_name, sizeof s_adv_name, "NullKey-%u", (unsigned)(s_slot + 1));

    if (s_running) {
        return start_adv_internal(true);
    }

    if (nimble_port_init() != ESP_OK) return false;

    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_sc_only = 1;
    ble_hs_cfg.sm_sec_lvl = 3;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();

    (void)ble_gatts_reset();
    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(s_gatt_svcs);
    if (rc == 0) rc = ble_gatts_add_svcs(s_gatt_svcs);
    if (rc != 0) {
        s_last_rc = rc;
        (void)nimble_port_deinit();
        return false;
    }
    (void)ble_svc_gap_device_name_set(s_adv_name);
    (void)ble_svc_gap_device_appearance_set(HID_APPEARANCE_KBD);

    portENTER_CRITICAL(&s_lock);
    s_connected = false;
    s_encrypted = false;
    s_authenticated = false;
    s_bonded = false;
    s_key16_ok = false;
    s_in_sub = false;
    s_in_sub_req = false;
    s_boot_sub = false;
    s_boot_sub_req = false;
    s_cons_sub = false;
    s_cons_sub_req = false;
    s_batt_sub = false;
    s_sync_active = false;
    s_sync_sub = false;
    s_sync_sub_req = false;
    s_sync_rx = NULL;
    s_att_mtu = 23;
    s_pairing = false;
    s_allow_repair = true;
    s_passkey = 0;
    s_proto_mode = 1;
    s_cons_in_rpt = 0;
    cts_reset_locked();
    s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
    s_task_exited = false;
    s_running = true;
    portEXIT_CRITICAL(&s_lock);

    nimble_port_freertos_init(nimble_task);
    return true;
}

bool hid_ble_readvertise(uint8_t slot)
{
    if (!s_running) return false;
    s_slot = slot % 3;
    snprintf(s_adv_name, sizeof s_adv_name, "NullKey-%u", (unsigned)(s_slot + 1));
    return start_adv_internal(true);
}

void hid_ble_stop(void)
{
    if (!s_running) return;
    portENTER_CRITICAL(&s_lock);
    s_running = false;
    s_on_disc = NULL;
    uint16_t ch = s_conn_handle;
    portEXIT_CRITICAL(&s_lock);

    (void)ble_gap_adv_stop();
    if (ch != BLE_HS_CONN_HANDLE_NONE) {
        (void)ble_gap_terminate(ch, BLE_ERR_REM_USER_CONN_TERM);
        vTaskDelay(pdMS_TO_TICKS(60));
    }
    (void)nimble_port_stop();
    for (int i = 0; i < 80 && !s_task_exited; ++i) {
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    if (s_task_exited) {
        (void)nimble_port_deinit();
    }

    portENTER_CRITICAL(&s_lock);
    s_connected = false;
    s_encrypted = false;
    s_authenticated = false;
    s_bonded = false;
    s_key16_ok = false;
    s_in_sub = false;
    s_in_sub_req = false;
    s_boot_sub = false;
    s_boot_sub_req = false;
    s_cons_sub = false;
    s_cons_sub_req = false;
    s_batt_sub = false;
    s_sync_active = false;
    s_synced = false;
    s_sync_sub = false;
    s_sync_sub_req = false;
    s_sync_rx = NULL;
    s_att_mtu = 23;
    s_pairing = false;
    s_allow_repair = false;
    s_passkey = 0;
    s_cons_in_rpt = 0;
    cts_reset_locked();
    s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
    portEXIT_CRITICAL(&s_lock);
}

bool hid_ble_sync_set_active(bool active, hid_ble_sync_rx_cb_t on_rx)
{
    portENTER_CRITICAL(&s_lock);
    s_sync_active = active;
    s_sync_rx = active ? on_rx : NULL;
    if (!active) {
        s_sync_sub = false;
        s_sync_sub_req = false;
    }
    bool running = s_running;
    bool synced = s_synced;
    bool connected = s_connected;
    portEXIT_CRITICAL(&s_lock);
    if (!running) return !active;
    if (!synced) return true; /* on_sync() will advertise with s_sync_active set */
    if (connected) {
        if (active) ble_svc_gatt_changed(0x0001, 0xFFFF);
        return true;
    }
    return start_adv_internal(active ? true : false);
}

uint16_t hid_ble_sync_mtu(void)
{
    uint16_t m = s_att_mtu;
    return m >= 23 ? m : 23;
}

bool hid_ble_sync_subscribed(void)
{
    return s_running && s_sync_active && s_connected && s_encrypted &&
           s_authenticated && s_bonded && s_key16_ok && s_sync_sub;
}

bool hid_ble_sync_notify(const uint8_t *data, size_t len)
{
    if (!data || len == 0) return false;
    for (int attempt = 0; attempt < 25; ++attempt) {
        uint16_t ch = s_conn_handle;
        if (!s_running || !s_sync_active || !s_connected || !s_encrypted ||
            !s_authenticated || !s_bonded || !s_key16_ok || !s_sync_sub ||
            ch == BLE_HS_CONN_HANDLE_NONE || s_sync_tx_handle == 0) {
            return false;
        }
        struct os_mbuf *om = ble_hs_mbuf_from_flat(data, (uint16_t)len);
        if (!om) {
            s_last_rc = BLE_HS_ENOMEM;
            vTaskDelay(pdMS_TO_TICKS(12));
            continue;
        }
        int rc = ble_gatts_notify_custom(ch, s_sync_tx_handle, om);
        s_last_rc = rc;
        if (rc == 0) return true;
        if (rc == BLE_HS_ENOMEM) {
            vTaskDelay(pdMS_TO_TICKS(12));
            continue;
        }
        return false;
    }
    return false;
}

void hid_ble_get_status(ble_hid_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    portENTER_CRITICAL(&s_lock);
    out->running = s_running;
    out->connected = s_connected;
    out->encrypted = s_encrypted;
    out->authenticated = s_authenticated;
    out->bonded = s_bonded;
    out->subscribed = (s_proto_mode == 0) ? s_boot_sub : s_in_sub;
    out->pairing = s_pairing;
    out->passkey = s_passkey;
    out->active_slot = s_slot;
    out->last_rc = s_last_rc;
    if (s_running) strncpy(out->adv_name, s_adv_name, sizeof out->adv_name - 1);
    portEXIT_CRITICAL(&s_lock);
    if (out->running) refresh_bonds(out->slot_bonded);
}

bool hid_ble_forget_all_bonds(void)
{
    if (!s_running) return false;
    ble_addr_t peers[4];
    for (int round = 0; round < 8; ++round) {
        int n = 0;
        if (ble_store_util_bonded_peers(peers, &n, 4) != 0) return false;
        if (n <= 0) break;
        for (int i = 0; i < n; ++i) (void)ble_store_util_delete_peer(&peers[i]);
    }
    portENTER_CRITICAL(&s_lock);
    uint16_t ch = s_conn_handle;
    s_encrypted = false;
    s_authenticated = false;
    s_bonded = false;
    s_key16_ok = false;
    s_in_sub = false;
    s_in_sub_req = false;
    s_boot_sub = false;
    s_boot_sub_req = false;
    s_cons_sub = false;
    s_cons_sub_req = false;
    s_sync_sub = false;
    s_sync_sub_req = false;
    s_pairing = false;
    s_passkey = 0;
    cts_reset_locked();
    portEXIT_CRITICAL(&s_lock);
    if (ch != BLE_HS_CONN_HANDLE_NONE) {
        (void)ble_gap_terminate(ch, BLE_ERR_REM_USER_CONN_TERM);
    }
    return true;
}

void hid_ble_set_battery(uint8_t pct)
{
    if (pct > 100) pct = 100;
    s_batt_pct = pct;
    portENTER_CRITICAL(&s_lock);
    bool ready = s_running && s_connected && s_batt_sub && s_batt_handle && s_conn_handle != BLE_HS_CONN_HANDLE_NONE;
    uint16_t ch = s_conn_handle;
    portEXIT_CRITICAL(&s_lock);
    if (ready) {
        struct os_mbuf *om = ble_hs_mbuf_from_flat(&pct, 1);
        if (om) (void)ble_gatts_notify_custom(ch, s_batt_handle, om);
    }
}

static bool send_report(const uint8_t report[8])
{
    uint16_t ch = s_conn_handle;
    uint16_t handle = (s_proto_mode == 0) ? s_boot_in_handle : s_kbd_in_handle;
    bool sub = (s_proto_mode == 0) ? s_boot_sub : s_in_sub;
    if (!s_running || !s_connected || !s_encrypted || !s_authenticated || !s_bonded || !s_key16_ok || !sub) {
        return false;
    }
    if (ch == BLE_HS_CONN_HANDLE_NONE || handle == 0) return false;
    memcpy((s_proto_mode == 0) ? s_boot_in_rpt : s_in_rpt, report, 8);
    struct os_mbuf *om = ble_hs_mbuf_from_flat(report, 8);
    if (!om) { s_last_rc = BLE_HS_ENOMEM; return false; }
    int rc = ble_gatts_notify_custom(ch, handle, om);
    s_last_rc = rc;
    return rc == 0;
}

bool hid_ble_send_key(uint8_t mod, uint8_t usage, uint8_t cadence_ms)
{
    uint8_t hold = cadence_ms < 24 ? 24 : cadence_ms;
    uint8_t down[8] = { mod, 0, usage, 0, 0, 0, 0, 0 };
    if (!send_report(down)) return false;
    vTaskDelay(pdMS_TO_TICKS(hold));
    uint8_t up[8] = { 0 };
    if (!send_report(up)) return false;
    vTaskDelay(pdMS_TO_TICKS(hold));
    return true;
}

bool hid_ble_type_text(const char *text, hid_layout_t layout, uint8_t cadence_ms,
                       void (*progress_cb)(uint8_t pct))
{
    bool sub = (s_proto_mode == 0) ? s_boot_sub : s_in_sub;
    if (!text || !s_connected || !s_encrypted || !s_authenticated || !s_bonded || !s_key16_ok || !sub) {
        return false;
    }
    if (!hid_layout_validate(layout, text, NULL)) return false;
    size_t len = strlen(text);
    for (size_t i = 0; i < len; ++i) {
        if (text[i] == '\r' && text[i + 1] == '\n') continue;
        hid_stroke_t st;
        if (!hid_layout_map(layout, text[i], &st)) return false;
        if (!hid_ble_send_key(st.mod, st.usage, cadence_ms)) return false;
        if (progress_cb) progress_cb((uint8_t)(((i + 1) * 100) / len));
    }
    return true;
}

static bool send_consumer_report(uint8_t bits)
{
    portENTER_CRITICAL(&s_lock);
    uint16_t ch = s_conn_handle;
    bool ok = s_running && s_connected && s_encrypted && s_authenticated &&
              s_bonded && s_key16_ok && s_cons_sub && (s_proto_mode == 1) &&
              ch != BLE_HS_CONN_HANDLE_NONE && s_cons_in_handle != 0;
    portEXIT_CRITICAL(&s_lock);
    if (!ok) return false;
    s_cons_in_rpt = bits;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(&bits, 1);
    if (!om) { s_last_rc = BLE_HS_ENOMEM; return false; }
    int rc = ble_gatts_notify_custom(ch, s_cons_in_handle, om);
    s_last_rc = rc;
    return rc == 0;
}

bool hid_ble_toggle_ios_kbd(void)
{
    if (!send_consumer_report(0x01)) return false;
    vTaskDelay(pdMS_TO_TICKS(35));
    return send_consumer_report(0x00);
}

bool hid_ble_poll_time_sync(uint64_t *out_utc)
{
    if (s_cts_ready && out_utc) {
        portENTER_CRITICAL(&s_lock);
        bool have = s_cts_ready;
        uint64_t utc = s_cts_utc;
        s_cts_ready = false;
        portEXIT_CRITICAL(&s_lock);
        if (have) {
            *out_utc = utc;
            return true;
        }
    }
    bool start_disc = false;
    uint16_t ch = BLE_HS_CONN_HANDLE_NONE;
    uint32_t gen = 0;
    portENTER_CRITICAL(&s_lock);
    if (s_running && s_connected && s_encrypted && s_authenticated &&
        s_bonded && s_key16_ok && s_cts_state == CTS_WAIT &&
        s_conn_handle != BLE_HS_CONN_HANDLE_NONE &&
        esp_timer_get_time() >= s_cts_due_us) {
        s_cts_state = CTS_DISC_SVC;
        ch = s_conn_handle;
        gen = s_cts_gen;
        start_disc = true;
    }
    portEXIT_CRITICAL(&s_lock);
    if (start_disc) {
        int rc = ble_gattc_disc_svc_by_uuid(ch, &s_cts_svc_uuid.u, cts_svc_cb, (void *)(uintptr_t)gen);
        if (rc != 0) {
            portENTER_CRITICAL(&s_lock);
            if (gen == s_cts_gen) s_cts_state = CTS_DONE;
            portEXIT_CRITICAL(&s_lock);
        }
    }
    return false;
}
