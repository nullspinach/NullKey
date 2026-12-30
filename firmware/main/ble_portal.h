#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "portal_core.h"

typedef struct {
    bool active;
    bool client_authed;
    bool subscribed;
    uint16_t mtu;
    char pin[8];
    uint32_t rem_sec;
    char diag[40];
} ble_portal_info_t;

typedef void (*ble_portal_stop_cb_t)(void);

/* Launch opt-in BLE GATT Sync Portal (runs on top of existing strict SC+MITM bond).
 * Commands execute strictly inside ble_portal_tick() on the 16 KB main task! */
bool ble_portal_start(vault_data_t *main_vault,
                      portal_save_cb_t on_save_main,
                      portal_clock_cb_t on_clock,
                      ble_portal_stop_cb_t on_stop);

void ble_portal_stop(void);
void ble_portal_tick(void);
void ble_portal_get_info(ble_portal_info_t *out);
bool ble_portal_take_dirty(void);
