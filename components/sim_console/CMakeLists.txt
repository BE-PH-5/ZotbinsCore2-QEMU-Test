idf_component_register(SRCS "sim_console.c"
                       INCLUDE_DIRS "include"
                       REQUIRES freertos
                       PRIV_REQUIRES usage_sensor fullness_sensor power_sensor esp_driver_uart vfs log)
