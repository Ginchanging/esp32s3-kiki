idf_component_register(
    SRCS "peripherals.c" "../../main/sht3x.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "../../main"
    PRIV_REQUIRES dash_model esp_driver_i2c esp_driver_gpio esp_driver_uart esp_timer)
