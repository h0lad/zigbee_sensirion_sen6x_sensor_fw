idf_component_register(SRCS "sen6x.c" "sen6x_protocol.c" "sen6x_monitor.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_driver_i2c esp_timer freertos)
