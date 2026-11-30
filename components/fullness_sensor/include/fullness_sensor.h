#pragma once

/**
 * @file fullness_sensor.h
 * @brief HC-SR04 bin fullness, as a pipeline stage.
 */

#include <stdint.h>
#include "driver/gpio.h"
#include "bin_types.h"

typedef struct
{
    gpio_num_t trig;
    gpio_num_t echo;
    uint16_t d_empty_mm;    //!< Sensor face to bin floor, bin empty. Measure it.
    uint16_t d_full_mm;     //!< Sensor face to trash at the "full" line. Measure it.
    uint16_t max_range_mm;  //!< d_empty_mm plus margin. Caps how long a ping may run.
    uint8_t samples;        //!< Readings per measurement. Odd number, try 5.
    uint16_t gap_ms;        //!< Delay between readings. Try 60.
    uint16_t max_spread_mm; //!< Warn if the burst disagrees by more than this. Try 150.
} fullness_cfg_t;

/** @brief Store configuration and set the pin directions. */
esp_err_t fullness_sensor_configure(const fullness_cfg_t *cfg);

/** @brief Median-filtered percentage, 0..100. Blocks for roughly samples*gap_ms. */
esp_err_t fullness_read(float *pct_out);

#include "sdkconfig.h"
#if CONFIG_ZB_SIM_SENSORS
// qemu only: queue up the distances the next pings will "measure"
// an empty queue makes the ping time out, like a sensor that never answers
esp_err_t fullness_sensor_sim_push_mm(uint32_t mm);
void fullness_sensor_sim_clear(void);
#endif

/* --- Pipeline stage hooks (see bin_types.h) --- */
esp_err_t fullness_stage_init(void);
esp_err_t fullness_stage_run(bin_reading_t *r);
