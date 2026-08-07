idf_component_register(
    SRCS
        "secure_channel.cpp"
        "replay_window.cpp"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash esp_log
    PRIV_REQUIRES mbedtls esp_hw_support
)
