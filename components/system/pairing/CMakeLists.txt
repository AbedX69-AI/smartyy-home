idf_component_register(
    SRCS
        "pairing.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        esp_timer
        esp_log
        protocol
        registry
)
