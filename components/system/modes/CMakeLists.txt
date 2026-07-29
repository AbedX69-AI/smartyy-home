idf_component_register(
    SRCS
        "room_modes.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        esp_timer
        esp_log
        config_store
        protocol
        registry
)
