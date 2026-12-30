#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hid_layouts.h"

typedef enum {
    USB_MODE_HID_SYNC = 0,   /* Composite HID Keyboard + Safe Sync CDC (VID 303A / PID 4001) */
    USB_MODE_PURE_HID = 1,   /* Single Boot Keyboard for iOS / strict BIOS (PID 4003) */
    USB_MODE_PORTAL_NCM = 2, /* Single CDC-NCM Ethernet Portal, zero radio (PID 4004) */
} usb_mode_t;

typedef void (*hid_usb_unmount_cb_t)(void);
typedef void (*hid_usb_event_cb_t)(void);

/* Install TinyUSB in the selected descriptor mode (single mode per boot). */
bool hid_usb_init(usb_mode_t mode, hid_usb_unmount_cb_t on_unmount);
void hid_usb_set_mount_cb(hid_usb_event_cb_t on_mount_or_resume);

/* Soft-detach/re-attach USB without tearing down TinyUSB. */
void hid_usb_disconnect(void);
void hid_usb_reconnect(hid_usb_unmount_cb_t on_unmount);

usb_mode_t hid_usb_mode(void);
bool hid_usb_is_pure_hid(void);
bool hid_usb_is_ncm(void);
bool hid_usb_mounted(void);
bool hid_usb_suspended(void);
bool hid_usb_active(void);

/* Fills out_mac[6] with the host-facing locally-administered MAC for CDC-NCM. */
void hid_usb_ncm_host_mac(uint8_t out_mac[6]);

bool hid_usb_send_key(uint8_t mod, uint8_t usage, uint8_t cadence_ms);
bool hid_usb_type_text(const char *text, hid_layout_t layout, uint8_t cadence_ms,
                       void (*progress_cb)(uint8_t pct));

/* Safe CDC ACM line/raw helpers (only active in USB_MODE_HID_SYNC). */
bool hid_usb_cdc_poll_line(char *out, size_t out_cap);
void hid_usb_cdc_write(const char *str);
int  hid_usb_cdc_read_raw(uint8_t *buf, size_t len, uint32_t timeout_ms);
void hid_usb_cdc_write_raw(const uint8_t *buf, size_t len);
