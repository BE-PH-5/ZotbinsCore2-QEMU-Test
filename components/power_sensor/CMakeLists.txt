idf_component_register(SRCS "power_sensor.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_i2c esp_driver_gpio freertos bin_types
                       PRIV_REQUIRES log)
