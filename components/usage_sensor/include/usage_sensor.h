#pragma once

/**
 * @file usage_sensor.h
 * @brief Breakbeam item counter. ISR-backed, debounced.
 *
 * This is the pipeline's trigger, not a stage: nothing else runs until
 * usage_wait() reports a validated item.
 */

#include <stdbool.h>
#include <stdint.h>
#include "driver/gpio.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef struct
{
    gpio_num_t pin;         //!< Breakbeam receiver output.
    bool broken_is_low;     //!< true when a broken beam reads low (pull-up wiring).
    uint16_t min_break_ms;  //!< Shorter than this is electrical noise. Try 8.
    uint16_t max_break_ms;  //!< Longer than this is an obstruction, not an item. Try 3000.
    uint16_t refractory_ms; //!< One tumbling item breaks the beam several times. Try 400.
} usage_cfg_t;

/**
 * @brief Configure the pin, create the edge queue, attach the ISR.
 *
 * gpio_install_isr_service() must already have been called by the application.
 */
esp_err_t usage_sensor_init(const usage_cfg_t *cfg);

/**
 * @brief Block until a validated item passes the beam.
 *
 * Edges are timestamped in the ISR and buffered, so the caller may stay away
 * for seconds running the rest of the chain without losing or mis-timing items.
 *
 * @param count_out  Receives the running item count. May be NULL.
 * @param t_us_out   Receives the ISR timestamp of the event. May be NULL.
 * @param timeout    Ticks to wait, or portMAX_DELAY.
 * @return true if an item was counted, false on timeout.
 */
bool usage_wait(uint32_t *count_out, int64_t *t_us_out, TickType_t timeout);

/** @brief Items counted since boot. */
uint32_t usage_count(void);

#include "sdkconfig.h"
#if CONFIG_ZB_SIM_SENSORS
// qemu only: push a fake beam edge into the same queue the isr uses,
// so the real debounce logic in usage_wait() runs on it
// broken = true when the beam gets blocked, t_us = when it happened
esp_err_t usage_sensor_sim_edge(bool broken, int64_t t_us);
#endif
