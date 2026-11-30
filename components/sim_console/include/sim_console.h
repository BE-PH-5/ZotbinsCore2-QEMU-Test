#pragma once

// starts the task that reads fake sensor commands from the serial console
// does nothing unless CONFIG_ZB_SIM_SENSORS is on
void sim_console_start(void);
