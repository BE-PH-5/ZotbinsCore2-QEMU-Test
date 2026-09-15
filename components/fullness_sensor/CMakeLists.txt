idf_component_register(SRCS "fullness_sensor.c"
                       INCLUDE_DIRS "include"
                       REQUIRES driver freertos esp_timer bin_types)
