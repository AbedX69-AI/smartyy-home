idf_component_register(
    SRCS
        "heartbeat.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        esp_timer
        esp_log
        protocol
        registry
)
