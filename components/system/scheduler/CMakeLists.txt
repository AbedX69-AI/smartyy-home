idf_component_register(
    SRCS "scheduler.cpp"
    INCLUDE_DIRS "."
    REQUIRES freertos esp_timer
)
