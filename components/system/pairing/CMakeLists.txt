idf_component_register(
    SRCS
        "pairing.cpp"
        "install_code.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        esp_timer
        esp_log
        protocol
        registry
        config_store
)
