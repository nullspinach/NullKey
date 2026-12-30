#include "hid_usb.h"

#include <stdio.h>
#include <string.h>

#include "class/cdc/cdc_device.h"
#include "class/hid/hid_device.h"
#include "crypto_vault.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tusb.h"
#include "tusb_cdc_acm.h"

enum {
    ITF_NUM_HID = 0,
    ITF_NUM_CDC = 1,
    ITF_NUM_CDC_DATA = 2,
    ITF_NUM_TOTAL_COMP = 3,
};

#define EPNUM_HID       0x81
#define EPNUM_CDC_NOTIF 0x82
#define EPNUM_CDC_OUT   0x03
#define EPNUM_CDC_IN    0x83

#define EPNUM_NCM_NOTIF 0x81
#define EPNUM_NCM_OUT   0x02
#define EPNUM_NCM_IN    0x82

static const uint8_t HID_REPORT_DESC[] = {
    TUD_HID_REPORT_DESC_KEYBOARD()
};

/* Composite HID + Safe CDC descriptor (PC sync & Windows/Linux/macOS) */
static const tusb_desc_device_t DEV_DESC_COMP = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = TUSB_CLASS_MISC,
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = 0x303A,
    .idProduct          = 0x4001,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01,
};

#define CFG_TOTAL_COMP (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN + TUD_CDC_DESC_LEN)

static const uint8_t CFG_DESC_COMP[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL_COMP, 0, CFG_TOTAL_COMP, 0, 100),
    TUD_HID_DESCRIPTOR(ITF_NUM_HID, 4, HID_ITF_PROTOCOL_KEYBOARD, sizeof(HID_REPORT_DESC), EPNUM_HID, 8, 10),
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, 5, EPNUM_CDC_NOTIF, 8, EPNUM_CDC_OUT, EPNUM_CDC_IN, 64),
};

/* Pure single-interface Boot Keyboard descriptor (iPhone 15 Pro USB-C & strict BIOS) */
static const tusb_desc_device_t DEV_DESC_PURE = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = 0x00,
    .bDeviceSubClass    = 0x00,
    .bDeviceProtocol    = 0x00,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = 0x303A,
    .idProduct          = 0x4003,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01,
};

#define CFG_TOTAL_PURE (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)

static const uint8_t CFG_DESC_PURE[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, CFG_TOTAL_PURE, 0, 100),
    TUD_HID_DESCRIPTOR(0, 4, HID_ITF_PROTOCOL_KEYBOARD, sizeof(HID_REPORT_DESC), EPNUM_HID, 8, 10),
};

#if defined(CFG_TUD_NCM) && CFG_TUD_NCM
/* Single-function CDC-NCM USB Ethernet Portal descriptor (iOS/Android/macOS/Linux/Win10+) */
static const tusb_desc_device_t DEV_DESC_NCM = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = TUSB_CLASS_MISC,
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = 0x303A,
    .idProduct          = 0x4004,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01,
};

#define CFG_TOTAL_NCM (TUD_CONFIG_DESC_LEN + TUD_CDC_NCM_DESC_LEN)

static const uint8_t CFG_DESC_NCM[] = {
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, CFG_TOTAL_NCM, 0, 100),
    /* STRID_NET_INTERFACE = 5, STRID_MAC = 6 (matches esp_tinyusb tusb_get_mac_string_id()) */
    TUD_CDC_NCM_DESCRIPTOR(0, 5, 6, EPNUM_NCM_NOTIF, 64, EPNUM_NCM_OUT, EPNUM_NCM_IN, 64, CFG_TUD_NET_MTU),
};
#endif

static const char *STR_DESC[6] = {
    (char[]){0x09, 0x04},
    "NullSpinach",
    "NullKey Hardware Key",
    "NSK2-H1",
    "NullKey HID Keyboard",
    "NullKey Safe Sync CDC",
};

static const char *STR_DESC_PURE[5] = {
    (char[]){0x09, 0x04},
    "NullSpinach",
    "NullKey Hardware Key",
    "NSK2-P1",
    "NullKey HID Keyboard",
};

#if defined(CFG_TUD_NCM) && CFG_TUD_NCM
static char s_ncm_mac_str[13];
static const char *STR_DESC_NCM[7] = {
    (char[]){0x09, 0x04},
    "NullSpinach",
    "NullKey USB Portal",
    "NSK2-N1",
    "NullKey Unused",
    "NullKey USB Net",
    s_ncm_mac_str,
};
#endif

static volatile bool s_installed;
static volatile bool s_mounted;
static volatile bool s_suspended;
static usb_mode_t s_mode = USB_MODE_HID_SYNC;
static volatile bool s_cdc_ready;
static volatile hid_usb_unmount_cb_t s_on_unmount;
static volatile hid_usb_event_cb_t s_on_mount;

static char s_cdc_line[96];
static size_t s_cdc_used;

static void clear_cdc_line(void)
{
    ns_memzero(s_cdc_line, sizeof s_cdc_line);
    s_cdc_used = 0;
}

void hid_usb_ncm_host_mac(uint8_t out_mac[6])
{
    if (!out_mac) return;
    if (esp_efuse_mac_get_default(out_mac) != ESP_OK) {
        out_mac[0] = 0x02; out_mac[1] = 0x4E; out_mac[2] = 0x4B;
        out_mac[3] = 0x00; out_mac[4] = 0x00; out_mac[5] = 0x02;
    } else {
        /* Locally administered, unicast, distinct from the ESP32 netif MAC (last byte ^ 1) */
        out_mac[0] = (uint8_t)((out_mac[0] & 0xFEu) | 0x02u);
        out_mac[5] = (uint8_t)(out_mac[5] ^ 0x02u);
    }
}

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return HID_REPORT_DESC;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                               hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen)
{
    (void)instance; (void)report_id; (void)report_type;
    if (buffer && reqlen >= 8) {
        memset(buffer, 0, 8);
        return 8;
    }
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                           hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize)
{
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)bufsize;
}

void tud_mount_cb(void)
{
    s_mounted = true;
    s_suspended = false;
    hid_usb_event_cb_t cb = s_on_mount;
    if (cb) cb();
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    s_suspended = true;
}

void tud_resume_cb(void)
{
    s_suspended = false;
    hid_usb_event_cb_t cb = s_on_mount;
    if (cb) cb();
}

void hid_usb_set_mount_cb(hid_usb_event_cb_t on_mount_or_resume)
{
    s_on_mount = on_mount_or_resume;
}

void tud_umount_cb(void)
{
    s_mounted = false;
    s_suspended = false;
    clear_cdc_line();
    hid_usb_unmount_cb_t cb = s_on_unmount;
    if (cb) cb();
}

bool hid_usb_init(usb_mode_t mode, hid_usb_unmount_cb_t on_unmount)
{
    if (s_installed) {
        hid_usb_reconnect(on_unmount);
        return true;
    }
    s_on_unmount = on_unmount;

    const tusb_desc_device_t *dev = &DEV_DESC_COMP;
    const uint8_t *cfg_desc = CFG_DESC_COMP;
    const char **strs = STR_DESC;
    int str_cnt = 6;

    if (mode == USB_MODE_PURE_HID) {
        dev = &DEV_DESC_PURE;
        cfg_desc = CFG_DESC_PURE;
        strs = STR_DESC_PURE;
        str_cnt = 5;
#if defined(CFG_TUD_NCM) && CFG_TUD_NCM
    } else if (mode == USB_MODE_PORTAL_NCM) {
        uint8_t mac[6];
        hid_usb_ncm_host_mac(mac);
        snprintf(s_ncm_mac_str, sizeof s_ncm_mac_str, "%02X%02X%02X%02X%02X%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        dev = &DEV_DESC_NCM;
        cfg_desc = CFG_DESC_NCM;
        strs = STR_DESC_NCM;
        str_cnt = 7;
#endif
    } else if (mode == USB_MODE_PORTAL_NCM) {
        return false;
    }

    const tinyusb_config_t cfg = {
        .device_descriptor = dev,
        .string_descriptor = strs,
        .string_descriptor_count = str_cnt,
        .external_phy = false,
        .configuration_descriptor = cfg_desc,
        .self_powered = false,
        .vbus_monitor_io = -1,
    };
    if (tinyusb_driver_install(&cfg) != ESP_OK) return false;
    s_mode = mode;
    if (mode == USB_MODE_HID_SYNC) {
        const tinyusb_config_cdcacm_t acm = {
            .usb_dev = TINYUSB_USBDEV_0,
            .cdc_port = TINYUSB_CDC_ACM_0,
        };
        if (tusb_cdc_acm_init(&acm) != ESP_OK) {
            (void)tud_disconnect();
            return false;
        }
        s_cdc_ready = true;
    }
    s_installed = true;
    return true;
}

/* Keep TinyUSB installed across USB<->BLE switches to avoid espressif/tinyusb 0.21 stubbed tud_deinit bug. */
void hid_usb_disconnect(void)
{
    if (!s_installed) return;
    s_on_unmount = NULL;
    clear_cdc_line();
    (void)tud_disconnect();
    s_mounted = false;
    s_suspended = false;
}

void hid_usb_reconnect(hid_usb_unmount_cb_t on_unmount)
{
    if (!s_installed) return;
    s_on_unmount = on_unmount;
    s_suspended = false;
    clear_cdc_line();
    (void)tud_connect();
}

usb_mode_t hid_usb_mode(void)     { return s_mode; }
bool hid_usb_is_pure_hid(void)    { return s_installed && s_mode == USB_MODE_PURE_HID; }
bool hid_usb_is_ncm(void)         { return s_installed && s_mode == USB_MODE_PORTAL_NCM; }

bool hid_usb_mounted(void)
{
    return s_installed && s_mounted && tud_mounted();
}

bool hid_usb_suspended(void)
{
    return s_installed && s_mounted && (s_suspended || tud_suspended());
}

bool hid_usb_active(void)
{
    return hid_usb_mounted() && !hid_usb_suspended();
}

static bool wait_hid_ready(uint32_t timeout_ms)
{
    uint32_t waited = 0;
    while (!tud_hid_ready()) {
        if (!hid_usb_mounted() || waited >= timeout_ms) return false;
        vTaskDelay(pdMS_TO_TICKS(2));
        waited += 2;
    }
    return true;
}

bool hid_usb_send_key(uint8_t mod, uint8_t usage, uint8_t cadence_ms)
{
    if (s_mode == USB_MODE_PORTAL_NCM || !hid_usb_mounted()) return false;
    if (!wait_hid_ready(250)) return false;
    uint8_t hold = cadence_ms < 4 ? 4 : cadence_ms;
    uint8_t keys[6] = { usage, 0, 0, 0, 0, 0 };
    bool ok = tud_hid_keyboard_report(0, mod, keys);
    vTaskDelay(pdMS_TO_TICKS(hold));
    if (!wait_hid_ready(250)) return false;
    bool rel_ok = tud_hid_keyboard_report(0, 0, NULL);
    vTaskDelay(pdMS_TO_TICKS(hold));
    return ok && rel_ok;
}

bool hid_usb_type_text(const char *text, hid_layout_t layout, uint8_t cadence_ms,
                       void (*progress_cb)(uint8_t pct))
{
    if (!text || s_mode == USB_MODE_PORTAL_NCM || !hid_usb_mounted()) return false;
    if (!hid_layout_validate(layout, text, NULL)) return false;
    size_t len = strlen(text);
    for (size_t i = 0; i < len; ++i) {
        if (text[i] == '\r' && text[i + 1] == '\n') continue;
        hid_stroke_t st;
        if (!hid_layout_map(layout, text[i], &st)) return false;
        if (!hid_usb_send_key(st.mod, st.usage, cadence_ms)) return false;
        if (progress_cb) progress_cb((uint8_t)(((i + 1) * 100) / len));
    }
    return true;
}

bool hid_usb_cdc_poll_line(char *out, size_t out_cap)
{
    if (!s_installed || !s_cdc_ready || !out || out_cap < 2) return false;
    uint8_t tmp[32];
    size_t rx = 0;
    if (tinyusb_cdcacm_read(TINYUSB_CDC_ACM_0, tmp, sizeof tmp, &rx) != ESP_OK || rx == 0) {
        return false;
    }
    for (size_t i = 0; i < rx; ++i) {
        char ch = (char)tmp[i];
        if (ch == '\r') continue;
        if (ch == '\n') {
            s_cdc_line[s_cdc_used] = '\0';
            strncpy(out, s_cdc_line, out_cap - 1);
            out[out_cap - 1] = '\0';
            clear_cdc_line();
            return true;
        }
        if (s_cdc_used + 1 < sizeof s_cdc_line) s_cdc_line[s_cdc_used++] = ch;
    }
    return false;
}

void hid_usb_cdc_write(const char *str)
{
    if (!s_installed || !s_cdc_ready || !str) return;
    (void)tinyusb_cdcacm_write_queue(TINYUSB_CDC_ACM_0, (const uint8_t *)str, strlen(str));
    (void)tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, pdMS_TO_TICKS(50));
}

int hid_usb_cdc_read_raw(uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    if (!s_installed || !s_cdc_ready || !buf || len == 0) return -1;
    size_t got = 0;
    uint32_t waited = 0;
    while (got < len && waited < timeout_ms) {
        size_t rx = 0;
        if (tinyusb_cdcacm_read(TINYUSB_CDC_ACM_0, buf + got, len - got, &rx) == ESP_OK && rx > 0) {
            got += rx;
        } else {
            vTaskDelay(pdMS_TO_TICKS(5));
            waited += 5;
        }
    }
    return (int)got;
}

void hid_usb_cdc_write_raw(const uint8_t *buf, size_t len)
{
    if (!s_installed || !s_cdc_ready || !buf || len == 0) return;
    size_t off = 0;
    uint32_t stalled_ms = 0;
    while (off < len && stalled_ms < 2000) {
        size_t chunk = len - off;
        if (chunk > 256) chunk = 256;
        size_t q = tinyusb_cdcacm_write_queue(TINYUSB_CDC_ACM_0, buf + off, chunk);
        (void)tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, pdMS_TO_TICKS(100));
        if (q == 0) {
            vTaskDelay(pdMS_TO_TICKS(5));
            stalled_ms += 5;
        } else {
            off += q;
            stalled_ms = 0;
        }
    }
}
