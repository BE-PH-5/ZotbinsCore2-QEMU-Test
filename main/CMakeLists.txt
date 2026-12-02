idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_driver_gpio freertos esp_timer nvs_flash esp_netif esp_event
                                bin_types usage_sensor fullness_sensor wifi_svc ble_link sim_console power_sensor camera_link)
