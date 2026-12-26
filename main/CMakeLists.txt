idf_component_register(SRCS "app_main.c" "pairing_button.c" "zigbee_router.c" "router_health.c" "router_diagnostics.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES sen6x esp-zigbee-lib esp_driver_gpio esp_timer esp_system esp_hw_support nvs_flash)
