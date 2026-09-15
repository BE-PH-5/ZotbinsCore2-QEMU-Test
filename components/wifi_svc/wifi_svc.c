/**
 * @file wifi_svc.c
 * @brief Wi-Fi station bring-up with exponential reconnect backoff.
 */

#include "wifi_svc.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

static const char *TAG = "wifi_svc";

#define WIFI_CONNECTED_BIT BIT0

static wifi_svc_cfg_t s_cfg;
static EventGroupHandle_t s_eg;
static esp_netif_t *s_netif;
static uint16_t s_retry_ms;
static esp_ip4_addr_t s_ip;
static bool s_stopping;
static esp_timer_handle_t s_retry_timer;

static void retry_timer_cb(void *arg)
{
    if (!s_stopping)
    {
        esp_wifi_connect();
    }
}

/*
 * Reconnect with backoff rather than an immediate retry loop. Hammering
 * esp_wifi_connect() against a down AP burns power and floods the log, and the
 * previous firmware's fixed six-attempt limit simply gave up forever.
 *
 * The wait is armed on a timer, never slept inline: this handler runs on the
 * default event loop task, and blocking it would stall every other system
 * event for the length of the backoff.
 */
static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    switch (id)
    {
    case WIFI_EVENT_STA_START:
        esp_wifi_connect();
        break;

    case WIFI_EVENT_STA_DISCONNECTED:
    {
        xEventGroupClearBits(s_eg, WIFI_CONNECTED_BIT);
        s_ip.addr = 0;

        if (s_stopping)
        {
            break;
        }

        const wifi_event_sta_disconnected_t *e = (const wifi_event_sta_disconnected_t *)data;
        ESP_LOGW(TAG, "disconnected (reason %d), retrying in %ums", e->reason, s_retry_ms);

        esp_timer_start_once(s_retry_timer, (uint64_t)s_retry_ms * 1000);
        s_retry_ms = ((uint32_t)s_retry_ms * 2 > s_cfg.retry_max_ms)
                         ? s_cfg.retry_max_ms
                         : (uint16_t)(s_retry_ms * 2);
        break;
    }

    default:
        break;
    }
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id != IP_EVENT_STA_GOT_IP)
    {
        return;
    }

    const ip_event_got_ip_t *e = (const ip_event_got_ip_t *)data;
    s_ip = e->ip_info.ip;
    s_retry_ms = s_cfg.retry_min_ms; /* Reset backoff on a good connection. */

    ESP_LOGI(TAG, "connected, ip " IPSTR, IP2STR(&s_ip));
    xEventGroupSetBits(s_eg, WIFI_CONNECTED_BIT);
}

esp_err_t wifi_svc_start(const wifi_svc_cfg_t *cfg)
{
    if (cfg == NULL || cfg->ssid == NULL || cfg->ssid[0] == '\0')
    {
        ESP_LOGE(TAG, "no SSID configured; set it with `idf.py menuconfig`");
        return ESP_ERR_INVALID_ARG;
    }

    s_cfg = *cfg;
    s_retry_ms = cfg->retry_min_ms ? cfg->retry_min_ms : 1000;
    s_stopping = false;

    s_eg = xEventGroupCreate();
    if (s_eg == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    const esp_timer_create_args_t timer_args = {
        .callback = retry_timer_cb,
        .name = "wifi_retry",
    };
    esp_err_t terr = esp_timer_create(&timer_args, &s_retry_timer);
    if (terr != ESP_OK)
    {
        return terr;
    }

    s_netif = esp_netif_create_default_wifi_sta();
    if (s_netif == NULL)
    {
        return ESP_FAIL;
    }

    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&init);
    if (err != ESP_OK)
    {
        return err;
    }

    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                              on_wifi_event, NULL, NULL);
    if (err != ESP_OK)
    {
        return err;
    }
    err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                              on_ip_event, NULL, NULL);
    if (err != ESP_OK)
    {
        return err;
    }

    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, cfg->ssid, sizeof(wc.sta.ssid));
    if (cfg->password != NULL)
    {
        strlcpy((char *)wc.sta.password, cfg->password, sizeof(wc.sta.password));
    }
    wc.sta.threshold.authmode = (cfg->password && cfg->password[0])
                                    ? WIFI_AUTH_WPA2_PSK
                                    : WIFI_AUTH_OPEN;

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK)
    {
        return err;
    }
    err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (err != ESP_OK)
    {
        return err;
    }

    /*
     * Wi-Fi and BT share one radio. Letting the station sleep between beacons
     * gives the BT controller air time and cuts idle current substantially.
     */
    err = esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    if (err != ESP_OK)
    {
        return err;
    }

    ESP_LOGI(TAG, "connecting to \"%s\"", cfg->ssid);
    return esp_wifi_start();
}

bool wifi_svc_is_connected(void)
{
    return s_eg && (xEventGroupGetBits(s_eg) & WIFI_CONNECTED_BIT);
}

bool wifi_svc_wait_connected(TickType_t timeout)
{
    if (s_eg == NULL)
    {
        return false;
    }
    return (xEventGroupWaitBits(s_eg, WIFI_CONNECTED_BIT, pdFALSE, pdTRUE, timeout) &
            WIFI_CONNECTED_BIT) != 0;
}

esp_err_t wifi_svc_get_ip(char *out, size_t len)
{
    if (out == NULL || len < 16)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!wifi_svc_is_connected())
    {
        out[0] = '\0';
        return ESP_ERR_INVALID_STATE;
    }
    snprintf(out, len, IPSTR, IP2STR(&s_ip));
    return ESP_OK;
}

esp_err_t wifi_svc_stop(void)
{
    s_stopping = true;
    esp_timer_stop(s_retry_timer);
    xEventGroupClearBits(s_eg, WIFI_CONNECTED_BIT);
    esp_wifi_disconnect();
    return esp_wifi_stop();
}
