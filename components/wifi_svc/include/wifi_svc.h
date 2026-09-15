#pragma once

/**
 * @file wifi_svc.h
 * @brief Station-mode Wi-Fi that comes up at boot and stays up.
 *
 * The service owns connection and reconnection only. It deliberately does not
 * block anything else: call wifi_svc_start() and carry on. Callers that need
 * the link either poll wifi_svc_is_connected() or wait on
 * wifi_svc_wait_connected() with a timeout they are willing to lose.
 *
 * Sensors must never be gated on this.
 */

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef struct
{
    const char *ssid;
    const char *password;  //!< NULL or "" for an open network.
    uint16_t retry_min_ms; //!< First reconnect delay. Try 1000.
    uint16_t retry_max_ms; //!< Backoff ceiling. Try 30000.
} wifi_svc_cfg_t;

/**
 * @brief Bring up netif, the Wi-Fi driver and the event handlers, then connect.
 *
 * Returns as soon as the connection attempt is under way. NVS, the default
 * event loop and esp_netif must already be initialised.
 */
esp_err_t wifi_svc_start(const wifi_svc_cfg_t *cfg);

/** @brief True once the AP has associated and DHCP has produced an IP. */
bool wifi_svc_is_connected(void);

/** @brief Block until connected, or until @p timeout ticks elapse. */
bool wifi_svc_wait_connected(TickType_t timeout);

/** @brief Copy the current IPv4 address as a string. Empty if not connected. */
esp_err_t wifi_svc_get_ip(char *out, size_t len);

esp_err_t wifi_svc_stop(void);
