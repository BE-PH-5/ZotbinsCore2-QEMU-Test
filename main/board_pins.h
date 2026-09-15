#pragma once

/**
 * @file board_pins.h
 * @brief Every pin assignment on the board, in one place.
 *
 * Keeping these together is what makes a double-assignment visible. The
 * static_asserts below catch the ones that are mechanical to check.
 */

#include "driver/gpio.h"

#define PIN_BREAKBEAM GPIO_NUM_18
#define PIN_US_TRIG GPIO_NUM_22
#define PIN_US_ECHO GPIO_NUM_23

/* GPIO34-39 are input-only and have no internal pull-ups. */
_Static_assert(PIN_BREAKBEAM < GPIO_NUM_34, "breakbeam needs an internal pull-up");
_Static_assert(PIN_US_TRIG < GPIO_NUM_34, "trigger must be an output-capable pin");

/*
 * Errata: do not use GPIO36/GPIO39 interrupts alongside ADC or Wi-Fi with
 * sleep enabled. See ESP32 ECO and Workarounds for Bugs, section 3.11.
 */
_Static_assert(PIN_BREAKBEAM != GPIO_NUM_36 && PIN_BREAKBEAM != GPIO_NUM_39,
               "breakbeam interrupt would hit the GPIO36/39 errata");

_Static_assert(PIN_BREAKBEAM != PIN_US_TRIG && PIN_BREAKBEAM != PIN_US_ECHO &&
                   PIN_US_TRIG != PIN_US_ECHO,
               "two peripherals are assigned the same pin");

/*
 * Reserved, do not reuse when adding stages:
 *   GPIO2  - strapping pin, changes boot mode. The old firmware put HX711 DT
 *            here and it caused boot failures.
 *   GPIO12 - strapping pin (flash voltage).
 *   GPIO6..11 - wired to SPI flash.
 */
