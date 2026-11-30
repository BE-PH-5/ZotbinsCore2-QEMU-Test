#pragma once

// ina219 power sensor driver (urmila's v/i boards: one on the input side of the
// power module, one on the output side)
//
// the driver part knows nothing about the pipeline, same as chad's other sensors
// (docs/adding_a_stage.md). the stage hooks at the bottom are the only part that
// knows bin_reading_t exists

#include <stdint.h>

#include "driver/gpio.h"
#include "driver/i2c_types.h"
#include "esp_err.h"
#include "sdkconfig.h"

#include "bin_types.h"

typedef enum
{
    POWER_IN = 0,  // board before the power module
    POWER_OUT = 1, // board after the power module
    POWER_CH_COUNT
} power_ch_t;

typedef struct
{
    uint8_t addr;            // 7 bit i2c address, set by the A1/A0 pins on the board
    uint32_t shunt_mohm;     // shunt resistor in milliohms (R4 on the v/i board)
    uint32_t current_lsb_ua; // what one bit of the current register is worth, in microamps
} ina219_cfg_t;

typedef struct
{
    float bus_v;      // voltage on the load side, in volts
    float shunt_mv;   // voltage across the shunt, in millivolts
    float current_ma; // negative means current flowing backwards through the shunt
    float power_mw;   // from the chip's power register
} ina219_reading_t;

// sets up the i2c bus the ina219s sit on (does nothing in the qemu sim build)
esp_err_t power_sensor_bus_init(i2c_port_num_t port, gpio_num_t sda, gpio_num_t scl);

// saves the settings for one channel, call before the stage init runs
esp_err_t ina219_configure(power_ch_t ch, const ina219_cfg_t *cfg);

// checks the chip answers and writes its calibration register
esp_err_t ina219_start(power_ch_t ch);

// reads bus voltage, shunt voltage, current and power from one chip
esp_err_t ina219_read(power_ch_t ch, ina219_reading_t *out);

#if CONFIG_ZB_SIM_INA219
// qemu only: set what the fake chip "sees". present = false makes it stop answering
// current_ma is the real current through the shunt, the fake chip works out its
// registers from that the same way the datasheet says the real one does
esp_err_t power_sensor_sim_set(power_ch_t ch, bool present, int32_t bus_mv, int32_t current_ma);
#endif

/* --- Pipeline stage hooks (see bin_types.h) --- */
esp_err_t power_in_stage_init(void);
esp_err_t power_in_stage_run(bin_reading_t *r);
esp_err_t power_out_stage_init(void);
esp_err_t power_out_stage_run(bin_reading_t *r);
