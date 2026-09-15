#pragma once

/**
 * @file ble_link.h
 * @brief BLE peripheral brought up and left advertising, with no services yet.
 *
 * Named ble_link rather than ble_svc because NimBLE already owns the ble_svc_*
 * namespace for its own GAP/GATT service layer.
 *
 * Starting this gets the controller and the NimBLE host running and the device
 * discoverable. Adding a GATT service later is a matter of registering it
 * before ble_link_start() is called; nothing here needs to change.
 */

#include <stdbool.h>
#include "esp_err.h"

/**
 * @brief Initialise the controller and NimBLE host, then advertise.
 *
 * @param name  Advertised device name, or NULL to derive "ZotBin-XXXX" from
 *              the last two bytes of the base MAC so bins are distinguishable.
 */
esp_err_t ble_link_start(const char *name);

/** @brief True once the host has synced and advertising is live. */
bool ble_link_is_advertising(void);

/** @brief Advertised name in use. Empty string before ble_link_start(). */
const char *ble_link_name(void);

esp_err_t ble_link_stop(void);
