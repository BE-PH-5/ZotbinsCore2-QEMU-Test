/**
 * @file usage_sensor.c
 * @brief Breakbeam ISR plus the debounce state machine that consumes it.
 */

#include "usage_sensor.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/queue.h"

static const char *TAG = "usage_sensor";

#define EDGE_QUEUE_DEPTH 16

/** One beam transition, timestamped by the ISR. */
typedef struct
{
    int64_t t_us;
    bool broken;
} edge_t;

static usage_cfg_t s_cfg;
static QueueHandle_t s_edge_q;
static int s_broken_level;

/* Owned exclusively by the task that calls usage_wait(). */
static uint32_t s_count;
static int64_t s_t_break;
static int64_t s_t_last;
static bool s_in_break;

/*
 * The ISR does three things and nothing else: read the clock, read the pin,
 * hand both to the task.
 *
 * The timestamp has to be taken here. If the task stamped the edge instead,
 * an edge that sat in the queue while the chain ran would be stamped on
 * arrival, sail through the refractory check, and double-count the item.
 *
 * The level is re-read rather than inferred from the edge type so that a
 * dropped edge self-corrects: the task always learns the *current* state.
 */
static void IRAM_ATTR breakbeam_isr(void *arg)
{
    edge_t e = {
        .t_us = esp_timer_get_time(),
        .broken = (gpio_get_level(s_cfg.pin) == s_broken_level),
    };

    BaseType_t hp = pdFALSE;
    xQueueSendFromISR(s_edge_q, &e, &hp);
    portYIELD_FROM_ISR(hp);
}

esp_err_t usage_sensor_init(const usage_cfg_t *cfg)
{
    if (cfg == NULL || !GPIO_IS_VALID_GPIO(cfg->pin))
    {
        return ESP_ERR_INVALID_ARG;
    }

    s_cfg = *cfg;
    s_broken_level = cfg->broken_is_low ? 0 : 1;

    s_edge_q = xQueueCreate(EDGE_QUEUE_DEPTH, sizeof(edge_t));
    if (s_edge_q == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    const gpio_config_t io = {
        .pin_bit_mask = 1ULL << cfg->pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = cfg->broken_is_low ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = cfg->broken_is_low ? GPIO_PULLDOWN_DISABLE : GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };

    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK)
    {
        return err;
    }

    err = gpio_isr_handler_add(cfg->pin, breakbeam_isr, NULL);
    if (err != ESP_OK)
    {
        return err;
    }

    ESP_LOGI(TAG, "breakbeam on GPIO%d, min=%ums max=%ums refractory=%ums",
             (int)cfg->pin, cfg->min_break_ms, cfg->max_break_ms, cfg->refractory_ms);
    return ESP_OK;
}

bool usage_wait(uint32_t *count_out, int64_t *t_us_out, TickType_t timeout)
{
    edge_t e;

    while (xQueueReceive(s_edge_q, &e, timeout) == pdTRUE)
    {
        if (e.broken)
        {
            s_t_break = e.t_us;
            s_in_break = true;
            continue;
        }

        if (!s_in_break)
        {
            continue; /* Restore without a matching break; resynchronise. */
        }
        s_in_break = false;

        const int64_t dur_ms = (e.t_us - s_t_break) / 1000;

        if (dur_ms < s_cfg.min_break_ms)
        {
            continue; /* Too brief to be an object. */
        }
        if (dur_ms > s_cfg.max_break_ms)
        {
            ESP_LOGW(TAG, "beam blocked for %lldms, not counting", dur_ms);
            continue;
        }
        if ((e.t_us - s_t_last) / 1000 < s_cfg.refractory_ms)
        {
            continue; /* Same item, still tumbling. */
        }

        s_t_last = e.t_us;
        s_count++;

        if (count_out != NULL)
        {
            *count_out = s_count;
        }
        if (t_us_out != NULL)
        {
            *t_us_out = e.t_us;
        }
        return true;
    }

    return false;
}

uint32_t usage_count(void)
{
    return s_count;
}

#if CONFIG_ZB_SIM_SENSORS
esp_err_t usage_sensor_sim_edge(bool broken, int64_t t_us)
{
    // same thing the isr does, except the test picks the time and the level
    const edge_t e = {.t_us = t_us, .broken = broken};
    return (xQueueSend(s_edge_q, &e, 0) == pdTRUE) ? ESP_OK : ESP_ERR_NO_MEM;
}
#endif
