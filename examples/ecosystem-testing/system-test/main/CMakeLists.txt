idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES driver esp_wifi esp_event esp_netif nvs_flash esp_timer
            config_store protocol registry pairing heartbeat device_runtime
)
