idf_component_register(SRCS "ext_main.c" "ext_audio.c"
    PRIV_REQUIRES campus_net kiki_peripherals dash_model esp_wifi esp_netif esp_event esp_timer
                  esp_driver_i2s nvs_flash app_update esp_system lwip)
