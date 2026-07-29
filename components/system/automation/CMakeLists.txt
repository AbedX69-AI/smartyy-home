idf_component_register(
    SRCS
        "automation.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        esp_timer
        esp_log
        protocol
        registry
        modes
)
