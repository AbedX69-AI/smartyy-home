idf_component_register(
    SRCS "sleep_manager.cpp"
    INCLUDE_DIRS "."
    REQUIRES freertos esp_hw_support
)
