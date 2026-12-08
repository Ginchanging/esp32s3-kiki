idf_component_register(SRCS "ext_main.c" "ext_audio.c" "ext_music.c" "ext_ota.c"
    PRIV_REQUIRES campus_net kiki_peripherals dash_model esp_wifi esp_netif esp_event esp_timer
                  esp_driver_i2s nvs_flash app_update esp_app_format esp_system lwip mbedtls)
if(EXT_OTA_TEST_FAIL_BOOT)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE EXT_OTA_TEST_FAIL_BOOT=1)
endif()
