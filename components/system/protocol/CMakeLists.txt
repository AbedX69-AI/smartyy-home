idf_component_register(
    SRCS
        "protocol.cpp"
        "protocol_types.cpp"
        "device_identity.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        freertos
        esp_timer
        esp_log
        config_store
        secure_channel
)
