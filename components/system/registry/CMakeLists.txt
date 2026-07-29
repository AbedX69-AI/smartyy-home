idf_component_register(
    SRCS
        "device_directory.cpp"
        "room_directory.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        esp_timer
        esp_log
        config_store
        protocol
)
