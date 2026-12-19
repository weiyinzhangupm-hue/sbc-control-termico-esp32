idf_component_register(SRCS "main.c" "sen62_hal.c" "cloud.c" "rpc_control.c" "relay_output.c"
    "water_level.c" "water_input.c" "probe_protocol.c" "probe_selftest.c"
    "probe_service.c" "probe_payload.c"
    "vendor/sen62_i2c.c" "vendor/sensirion_common.c" "vendor/sensirion_i2c.c"
    INCLUDE_DIRS "." "vendor"
    REQUIRES esp_driver_i2c esp_driver_gpio esp_timer esp_wifi esp_event
             esp_netif nvs_flash mqtt mbedtls json
    PRIV_REQUIRES esp_driver_uart esp_rom)
