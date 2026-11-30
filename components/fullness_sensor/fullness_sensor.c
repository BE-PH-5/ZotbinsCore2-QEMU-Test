/**
 * @file fullness_sensor.c
 * @brief HC-SR04 driver plus median filtering and the bin-geometry conversion.
 */

#include "fullness_sensor.h"

#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "fullness";

/* Round-trip microseconds per millimetre at ~343 m/s. dt_us * 10 / 58 == mm. */
#define US_NUM 10
#define US_DEN 58

#define PING_TIMEOUT_US 6000

static fullness_cfg_t s_cfg;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

/**
 * @brief One ping.
 *
 * Only the 10 us trigger pulse runs inside a critical section; it is short and
 * needs the precision. The echo wait deliberately does NOT hold one. The
 * vendored esp-idf-lib driver keeps interrupts off for the whole measurement,
 * which at long range is tens of milliseconds and drops breakbeam edges.
 * If this poll loop is preempted we overshoot the echo and read too far, which
 * the median in fullness_read() absorbs. Losing an item never would be.
 */
#if CONFIG_ZB_SIM_SENSORS
// qemu has no gpio to ping with, so a ping just takes the next queued distance
// everything after the ping (median, spread warning, percent math) is the real code
#define SIM_Q_LEN 32
static uint32_t s_sim_mm[SIM_Q_LEN];
static int s_sim_head, s_sim_n;

esp_err_t fullness_sensor_sim_push_mm(uint32_t mm)
{
    if (s_sim_n == SIM_Q_LEN)
    {
        return ESP_ERR_NO_MEM;
    }
    taskENTER_CRITICAL(&s_mux);
    s_sim_mm[(s_sim_head + s_sim_n) % SIM_Q_LEN] = mm;
    s_sim_n++;
    taskEXIT_CRITICAL(&s_mux);
    return ESP_OK;
}

void fullness_sensor_sim_clear(void)
{
    taskENTER_CRITICAL(&s_mux);
    s_sim_n = 0;
    taskEXIT_CRITICAL(&s_mux);
}

static esp_err_t hcsr04_measure_mm(uint32_t *out_mm)
{
    esp_err_t err = ESP_ERR_TIMEOUT; // nothing queued = sensor never answered
    taskENTER_CRITICAL(&s_mux);
    if (s_sim_n > 0)
    {
        *out_mm = s_sim_mm[s_sim_head];
        s_sim_head = (s_sim_head + 1) % SIM_Q_LEN;
        s_sim_n--;
        err = ESP_OK;
    }
    taskEXIT_CRITICAL(&s_mux);
    return err;
}
#else
static esp_err_t hcsr04_measure_mm(uint32_t *out_mm)
{
    portENTER_CRITICAL(&s_mux);
    gpio_set_level(s_cfg.trig, 0);
    esp_rom_delay_us(4);
    gpio_set_level(s_cfg.trig, 1);
    esp_rom_delay_us(10);
    gpio_set_level(s_cfg.trig, 0);
    portEXIT_CRITICAL(&s_mux);

    if (gpio_get_level(s_cfg.echo))
    {
        return ESP_ERR_INVALID_STATE; /* Previous ping still in flight. */
    }

    const int64_t t0 = esp_timer_get_time();
    while (!gpio_get_level(s_cfg.echo))
    {
        if (esp_timer_get_time() - t0 > PING_TIMEOUT_US)
        {
            return ESP_ERR_TIMEOUT; /* Sensor never answered. */
        }
    }

    const int64_t t_echo = esp_timer_get_time();
    const int64_t limit = (int64_t)s_cfg.max_range_mm * US_DEN / US_NUM;

    while (gpio_get_level(s_cfg.echo))
    {
        if (esp_timer_get_time() - t_echo > limit)
        {
            return ESP_ERR_NOT_FOUND; /* Nothing within max_range_mm. */
        }
    }

    *out_mm = (uint32_t)((esp_timer_get_time() - t_echo) * US_NUM / US_DEN);
    return ESP_OK;
}
#endif

static void sort_u32(uint32_t *a, int n)
{
    for (int i = 1; i < n; i++)
    {
        const uint32_t k = a[i];
        int j = i - 1;
        while (j >= 0 && a[j] > k)
        {
            a[j + 1] = a[j];
            j--;
        }
        a[j + 1] = k;
    }
}

esp_err_t fullness_sensor_configure(const fullness_cfg_t *cfg)
{
    if (cfg == NULL || cfg->d_empty_mm <= cfg->d_full_mm || cfg->samples == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }
    s_cfg = *cfg;

    const gpio_config_t trig_io = {
        .pin_bit_mask = 1ULL << cfg->trig,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    const gpio_config_t echo_io = {
        .pin_bit_mask = 1ULL << cfg->echo,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    esp_err_t err = gpio_config(&trig_io);
    if (err != ESP_OK)
    {
        return err;
    }
    err = gpio_config(&echo_io);
    if (err != ESP_OK)
    {
        return err;
    }

    return gpio_set_level(cfg->trig, 0);
}

esp_err_t fullness_read(float *pct_out)
{
    if (pct_out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t d[16];
    const uint8_t want = (s_cfg.samples > 16) ? 16 : s_cfg.samples;
    int n = 0;

    for (uint8_t i = 0; i < want; i++)
    {
        uint32_t mm;
        if (hcsr04_measure_mm(&mm) == ESP_OK)
        {
            d[n++] = mm;
        }
        vTaskDelay(pdMS_TO_TICKS(s_cfg.gap_ms));
    }

    if (n < 3)
    {
        ESP_LOGW(TAG, "only %d/%u readings usable", n, want);
        return ESP_ERR_TIMEOUT;
    }

    sort_u32(d, n);
    const uint32_t median = d[n / 2];

    if (d[n - 1] - d[0] > s_cfg.max_spread_mm)
    {
        ESP_LOGW(TAG, "burst spread %lumm exceeds %umm, surface may be uneven",
                 (unsigned long)(d[n - 1] - d[0]), s_cfg.max_spread_mm);
    }

    /*
     * Bin geometry, not sensor range. Dividing by the sensor's maximum range
     * is what made an empty bin read ~87% full in the previous firmware.
     */
    float pct = 100.0f * ((float)s_cfg.d_empty_mm - (float)median) /
                ((float)s_cfg.d_empty_mm - (float)s_cfg.d_full_mm);

    if (pct < 0.0f)
    {
        pct = 0.0f;
    }
    if (pct > 100.0f)
    {
        pct = 100.0f;
    }

    ESP_LOGI(TAG, "median %lumm over %d readings -> %.0f%%",
             (unsigned long)median, n, pct);
    *pct_out = pct;
    return ESP_OK;
}

esp_err_t fullness_stage_init(void)
{
    return ESP_OK; /* Pins are configured by fullness_sensor_configure(). */
}

esp_err_t fullness_stage_run(bin_reading_t *r)
{
    return fullness_read(&r->fullness_pct);
}
