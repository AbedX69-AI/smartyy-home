idf_component_register(
    SRCS
        "device_runtime.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        esp_wifi
        esp_event
        esp_netif
        esp_now
        nvs_flash
        esp_log
        config_store
        secure_channel
        protocol
        pairing
        heartbeat
)
