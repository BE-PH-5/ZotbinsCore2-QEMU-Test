#pragma once

/**
 * @file bin_types.h
 * @brief Shared data contract for the acquisition pipeline.
 *
 * This header has no dependencies on any sensor. Sensors depend on it;
 * it depends on nothing. That is what keeps the component graph acyclic.
 */

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/** Bit per stage, set in bin_reading_t::valid when that stage succeeds. */
#define BIN_VALID_FULLNESS (1u << 0)
#define BIN_VALID_WEIGHT (1u << 1)
#define BIN_VALID_IMAGE (1u << 2)
#define BIN_VALID_POWER_IN (1u << 3)
#define BIN_VALID_POWER_OUT (1u << 4)

/**
 * @brief One disposal event and everything measured about it.
 *
 * Plain old data, no pointers, no ownership. Stages fill their own fields;
 * sinks read them. Never trust a field whose bit is missing from `valid`.
 */
typedef struct
{
    uint32_t count;    //!< Items since boot, from the breakbeam. Always valid.
    int64_t t_mono_us; //!< esp_timer_get_time() when the item passed the beam.
    uint32_t valid;    //!< Bitmask of BIN_VALID_*; which fields below are real.

    float fullness_pct; //!< 0..100, valid iff BIN_VALID_FULLNESS.
    float weight_g;     //!< grams, valid iff BIN_VALID_WEIGHT.

    float in_bus_v;       //!< volts on the input-side v/i board, valid iff BIN_VALID_POWER_IN.
    float in_current_ma;  //!< mA through the input-side shunt, valid iff BIN_VALID_POWER_IN.
    float out_bus_v;      //!< volts on the output-side v/i board, valid iff BIN_VALID_POWER_OUT.
    float out_current_ma; //!< mA through the output-side shunt, valid iff BIN_VALID_POWER_OUT.
} bin_reading_t;

/**
 * @brief One link in the chain.
 *
 * Sensors write into the reading; sinks (publish, log, SD card) read from it.
 * Both use the same signature, so both are just rows in the stage table.
 */
typedef struct
{
    const char *name;                   //!< For logs. Keep it short.
    esp_err_t (*init)(void);            //!< Called once at boot. NULL if none.
    esp_err_t (*run)(bin_reading_t *r); //!< Called once per item, in table order.
    uint16_t pre_delay_ms;              //!< Settle time to wait *before* running.
    bool required;                      //!< If true, a failure aborts the rest of the chain.
    uint32_t valid_bit;                 //!< BIN_VALID_* to set on success, or 0 for sinks.
} bin_stage_t;
