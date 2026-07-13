idf_component_register(
    SRCS "event_logger.cpp"
    INCLUDE_DIRS "."
    REQUIRES freertos esp_timer
)
