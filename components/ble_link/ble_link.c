/**
 * @file ble_link.c
 * @brief NimBLE peripheral bring-up and connectable advertising.
 */

#include "ble_link.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_mac.h"

#include "sdkconfig.h"
#if CONFIG_BT_ENABLED

#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"

static const char *TAG = "ble_link";

static char s_name[32];
static uint8_t s_own_addr_type;
static bool s_advertising;

static void start_advertising(void);

static int on_gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type)
    {
    case BLE_GAP_EVENT_CONNECT:
        ESP_LOGI(TAG, "connect %s", event->connect.status == 0 ? "ok" : "failed");
        s_advertising = false;
        if (event->connect.status != 0)
        {
            start_advertising(); /* Attempt failed, get back on the air. */
        }
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnect (reason 0x%x)", event->disconnect.reason);
        start_advertising();
        break;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        start_advertising();
        break;

    default:
        break;
    }
    return 0;
}

static void start_advertising(void)
{
    struct ble_hs_adv_fields fields = {0};

    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.tx_pwr_lvl_is_present = 1;
    fields.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;
    fields.name = (uint8_t *)s_name;
    fields.name_len = (uint8_t)strlen(s_name);
    fields.name_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0)
    {
        ESP_LOGE(TAG, "ble_gap_adv_set_fields failed: %d", rc);
        return;
    }

    struct ble_gap_adv_params adv = {0};
    adv.conn_mode = BLE_GAP_CONN_MODE_UND; /* Connectable, undirected. */
    adv.disc_mode = BLE_GAP_DISC_MODE_GEN; /* Generally discoverable. */

    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &adv, on_gap_event, NULL);
    if (rc != 0)
    {
        ESP_LOGE(TAG, "ble_gap_adv_start failed: %d", rc);
        return;
    }

    s_advertising = true;
    ESP_LOGI(TAG, "advertising as \"%s\"", s_name);
}

/* Called by the host once the controller is up and the stack is usable. */
static void on_host_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0)
    {
        ESP_LOGE(TAG, "no usable BLE address: %d", rc);
        return;
    }

    rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0)
    {
        ESP_LOGE(TAG, "ble_hs_id_infer_auto failed: %d", rc);
        return;
    }

    start_advertising();
}

static void on_host_reset(int reason)
{
    ESP_LOGW(TAG, "host reset, reason %d", reason);
    s_advertising = false;
}

static void host_task(void *param)
{
    nimble_port_run(); /* Returns only when nimble_port_stop() is called. */
    nimble_port_freertos_deinit();
}

static void default_name(char *out, size_t len)
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_BT);
    snprintf(out, len, "ZotBin-%02X%02X", mac[4], mac[5]);
}

esp_err_t ble_link_start(const char *name)
{
    (void)name;
    return ESP_ERR_NOT_SUPPORTED;
}
{
    if (name != NULL && name[0] != '\0')
    {
        strlcpy(s_name, name, sizeof(s_name));
    }
    else
    {
        default_name(s_name, sizeof(s_name));
    }

    esp_err_t err = nimble_port_init(); /* Brings up the controller too. */
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(err));
        return err;
    }

    ble_hs_cfg.sync_cb = on_host_sync;
    ble_hs_cfg.reset_cb = on_host_reset;

    ble_svc_gap_init();
    int rc = ble_svc_gap_device_name_set(s_name);
    if (rc != 0)
    {
        ESP_LOGE(TAG, "device name set failed: %d", rc);
        return ESP_FAIL;
    }

    /* Advertising starts from on_host_sync(), not here. */
    nimble_port_freertos_init(host_task);

    ESP_LOGI(TAG, "NimBLE host started, waiting for sync");
    return ESP_OK;
}

bool ble_link_is_advertising(void)
{
    return s_advertising;
}

const char *ble_link_name(void)
{
    return s_name;
}

esp_err_t ble_link_stop(void)
{
    if (s_advertising)
    {
        ble_gap_adv_stop();
        s_advertising = false;
    }
    return nimble_port_stop();
}

#else /* !CONFIG_BT_ENABLED */

/* bluetooth is off in this build (the qemu build turns it off because qemu has no bt hardware)
 * these stubs keep the same api so main.c doesn't change */
esp_err_t ble_link_start(const char *name) { (void)name; return ESP_ERR_NOT_SUPPORTED; }
bool ble_link_is_advertising(void) { return false; }
const char *ble_link_name(void) { return ""; }
esp_err_t ble_link_stop(void) { return ESP_ERR_NOT_SUPPORTED; }

#endif /* CONFIG_BT_ENABLED */
