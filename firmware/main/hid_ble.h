#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "hid_layouts.h"

typedef struct {
    bool running;
    bool connected;
    bool encrypted;
    bool authenticated;
    bool bonded;
    bool subscribed;
    bool pairing;
    uint32_t passkey;
    uint8_t active_slot;
    bool slot_bonded[3];
    char adv_name[20];
    int last_rc;
} ble_hid_status_t;

typedef void (*hid_ble_disc_cb_t)(void);
typedef void (*hid_ble_sync_rx_cb_t)(const uint8_t *data, size_t len);

/* Standalone hardened NimBLE HOGP Keyboard (LE SC + MITM Passkey + 16B key ONLY)
 * + permanent opt-in NullKey Sync Service (gated by runtime active flag + strict SC+MITM). */
bool hid_ble_start(uint8_t slot, hid_ble_disc_cb_t on_disconnect);
void hid_ble_stop(void);
bool hid_ble_readvertise(uint8_t slot);
void hid_ble_get_status(ble_hid_status_t *out);
bool hid_ble_forget_all_bonds(void);
void hid_ble_set_battery(uint8_t pct);

bool     hid_ble_sync_set_active(bool active, hid_ble_sync_rx_cb_t on_rx);
uint16_t hid_ble_sync_mtu(void);
bool     hid_ble_sync_subscribed(void);
bool     hid_ble_sync_notify(const uint8_t *data, size_t len);

bool hid_ble_type_text(const char *text, hid_layout_t layout, uint8_t cadence_ms,
                       void (*progress_cb)(uint8_t pct));
bool hid_ble_send_key(uint8_t mod, uint8_t usage, uint8_t cadence_ms);

/* Send Consumer Control AL Keyboard Layout (0x01AE) to toggle iOS/iPadOS touch keyboard */
bool hid_ble_toggle_ios_kbd(void);

/* Non-blocking Apple/SIG Current Time Service (0x1805) sync; returns true once per connection */
bool hid_ble_poll_time_sync(uint64_t *out_utc);
