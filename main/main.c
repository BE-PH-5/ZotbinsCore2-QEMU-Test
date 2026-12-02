/**
 * @file main.c
 * @brief Application entry point and the acquisition pipeline.
 *
 * The shape of the system is one trigger and an ordered chain:
 *
 *     breakbeam ISR -> edge queue -> [bin_task] -> stage -> stage -> ...
 *
 * usage_wait() is the trigger and is deliberately not a stage; nothing runs
 * until an item has actually passed the beam. Everything after it is a row in
 * k_stages[], executed in array order. Adding a component means writing its
 * two stage hooks and adding one row. bin_task() itself does not change.
 */

#include <stdio.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"

#include "ble_link.h"
#include "bin_types.h"
#include "board_pins.h"
#include "camera_link.h"
#include "fullness_sensor.h"
#include "power_sensor.h"
#include "usage_sensor.h"
#include "wifi_svc.h"
#include "sim_console.h"

static const char *TAG = "bin";

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* Time for an item to reach the bottom and stop moving before we measure. */
#define SETTLE_MS 1500

/*
 * The chain. Order here is the order of execution.
 *
 * pre_delay_ms is charged before the stage runs, so settle time is declared
 * next to the stage that needs it rather than buried in the task body.
 *
 * required=false means a failure degrades the reading and the chain carries on;
 * the stage's valid_bit simply stays clear so later stages know not to trust
 * the field. required=true aborts the rest of the chain for this item.
 *
 * Stages to come slot in like this:
 *   { "weight",  weight_stage_init,  weight_stage_run,  0, false, BIN_VALID_WEIGHT },
 *   { "publish", publish_stage_init, publish_stage_run, 0, false, 0 },
 * A sink such as publish uses the same signature; it reads the reading instead
 * of writing to it, and carries valid_bit 0.
 */
static const bin_stage_t k_stages[] = {
#if CONFIG_ZB_CAMERA_LINK
    // first, so the photo request goes out right when the item passes the beam. it only waits for the
    // camera module's ack, the class comes back later (see camera_link.c). off by default until the
    // camera module exists (Kconfig ZB_CAMERA_LINK), the qemu build turns it on
    {
        .name = "camera",
        .init = camera_stage_init,
        .run = camera_stage_run,
        .pre_delay_ms = 0,
        .required = false,
        .valid_bit = BIN_VALID_IMAGE,
    },
#endif
    {
        .name = "fullness",
        .init = fullness_stage_init,
        .run = fullness_stage_run,
        .pre_delay_ms = SETTLE_MS,
        .required = false,
        .valid_bit = BIN_VALID_FULLNESS,
    },
    // the two v/i boards. no settle time, fullness already waited for the item to land
    {
        .name = "power_in",
        .init = power_in_stage_init,
        .run = power_in_stage_run,
        .pre_delay_ms = 0,
        .required = false,
        .valid_bit = BIN_VALID_POWER_IN,
    },
    {
        .name = "power_out",
        .init = power_out_stage_init,
        .run = power_out_stage_run,
        .pre_delay_ms = 0,
        .required = false,
        .valid_bit = BIN_VALID_POWER_OUT,
    },
};

/* Cleared for any stage whose init failed, so run() is never called on it. */
static bool s_stage_ok[ARRAY_LEN(k_stages)];

static void bin_task(void *arg)
{
    bin_reading_t r;

    for (;;)
    {
        if (!usage_wait(&r.count, &r.t_mono_us, portMAX_DELAY))
        {
            continue;
        }
        r.valid = 0;

        for (size_t i = 0; i < ARRAY_LEN(k_stages); i++)
        {
            const bin_stage_t *s = &k_stages[i];

            if (!s_stage_ok[i])
            {
                continue;
            }
            if (s->pre_delay_ms != 0)
            {
                vTaskDelay(pdMS_TO_TICKS(s->pre_delay_ms));
            }

            const esp_err_t err = s->run(&r);
            if (err == ESP_OK)
            {
                r.valid |= s->valid_bit;
                continue;
            }

            ESP_LOGW(TAG, "stage '%s' failed: %s", s->name, esp_err_to_name(err));
            if (s->required)
            {
                ESP_LOGW(TAG, "aborting chain for item %lu", (unsigned long)r.count);
                break;
            }
        }

        ESP_LOGI(TAG, "item %lu  fullness %s%.0f%%",
                 (unsigned long)r.count,
                 (r.valid & BIN_VALID_FULLNESS) ? "" : "(stale) ",
                 r.fullness_pct);
    }
}

static esp_err_t pipeline_init(void)
{
    for (size_t i = 0; i < ARRAY_LEN(k_stages); i++)
    {
        const esp_err_t err = k_stages[i].init ? k_stages[i].init() : ESP_OK;
        s_stage_ok[i] = (err == ESP_OK);

        if (err != ESP_OK)
        {
            /*
             * A dead stage is logged loudly and skipped for the life of the
             * run. It is not allowed to be silently ignored, and it does not
             * stop the stages that do work from running.
             */
            ESP_LOGE(TAG, "stage '%s' init failed: %s, disabling it",
                     k_stages[i].name, esp_err_to_name(err));
        }
    }
    return ESP_OK;
}

/**
 * @brief Bring up the radios. Neither is required for acquisition to work.
 *
 * Wi-Fi and BLE share one 2.4 GHz radio; software coexistence arbitrates
 * between them and is enabled in sdkconfig.defaults. Failures here are logged
 * and tolerated: a bin with no network must still count items.
 */
static void radios_start(void)
{
    const wifi_svc_cfg_t wifi_cfg = {
        .ssid = CONFIG_ZB_WIFI_SSID,
        .password = CONFIG_ZB_WIFI_PASSWORD,
        .retry_min_ms = 1000,
        .retry_max_ms = 30000,
    };

    esp_err_t err = wifi_svc_start(&wifi_cfg);
    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "Wi-Fi unavailable: %s", esp_err_to_name(err));
    }

    err = ble_link_start(NULL); /* NULL derives ZotBin-XXXX from the MAC. */
    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "BLE unavailable: %s", esp_err_to_name(err));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "ZotBinsCore2 starting, %lu bytes free",
             (unsigned long)esp_get_free_heap_size());

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /*
     * Radios are started but never waited on. The previous firmware blocked
     * app_main on an MQTT connection before touching a sensor, so a bin with a
     * flaky uplink recorded nothing at all.
     */
    radios_start();

    /*
     * Installed once, here. Burying this inside a sensor's init is what made
     * the second sensor to want an interrupt fail with ESP_ERR_INVALID_STATE
     * in the previous firmware.
     */
    ESP_ERROR_CHECK(gpio_install_isr_service(ESP_INTR_FLAG_IRAM));

    const usage_cfg_t usage_cfg = {
        .pin = PIN_BREAKBEAM,
        .broken_is_low = true,
        .min_break_ms = 8,
        .max_break_ms = 3000,
        .refractory_ms = 400,
    };
    ESP_ERROR_CHECK(usage_sensor_init(&usage_cfg));

    const fullness_cfg_t fullness_cfg = {
        .trig = PIN_US_TRIG,
        .echo = PIN_US_ECHO,
        .d_empty_mm = 750, /* TODO: measure on the real bin */
        .d_full_mm = 100,  /* TODO: measure on the real bin */
        .max_range_mm = 1200,
        .samples = 5,
        .gap_ms = 60,
        .max_spread_mm = 150,
    };
    ESP_ERROR_CHECK(fullness_sensor_configure(&fullness_cfg));

    // the v/i boards: PowerSensor v3 (INA219, R4 = 0.1 ohm shunt)
    // addresses are the plan (0x40 in, 0x41 out), today both boards are 0x40 and the designer is changing it
    // current_lsb 100 uA covers the whole +-320 mV range the chip powers up in (3.2 A with 0.1 ohm)
    // TODO: swap in the real max current per board once we know it
    ESP_ERROR_CHECK(power_sensor_bus_init(I2C_NUM_0, PIN_I2C_SDA, PIN_I2C_SCL));
    const ina219_cfg_t power_in_cfg = {.addr = 0x40, .shunt_mohm = 100, .current_lsb_ua = 100};
    const ina219_cfg_t power_out_cfg = {.addr = 0x41, .shunt_mohm = 100, .current_lsb_ua = 100};
    ESP_ERROR_CHECK(ina219_configure(POWER_IN, &power_in_cfg));
    ESP_ERROR_CHECK(ina219_configure(POWER_OUT, &power_out_cfg));

    ESP_ERROR_CHECK(pipeline_init());

    xTaskCreate(bin_task, "bin", 3584, NULL, 5, NULL);

    // qemu only: fake sensors fed from the serial console (empty function otherwise)
    sim_console_start();

    ESP_LOGI(TAG, "startup complete, %lu bytes free",
             (unsigned long)esp_get_free_heap_size());
}
