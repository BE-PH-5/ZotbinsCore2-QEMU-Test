idf_component_register(SRCS "fullness_sensor.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_gpio freertos esp_timer bin_types)
