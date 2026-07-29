idf_component_register(
    SRCS
        "room_controller.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        esp_timer
        esp_log
        protocol
        registry
)
