idf_component_register(
    SRCS "main.c" "../../../src/network_time.c"
    INCLUDE_DIRS "../../../include" "../build"
    REQUIRES esp_eth esp_event esp_netif esp_timer nvs_flash wireguard)
