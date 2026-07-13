idf_component_register(
    SRCS "device_registry.cpp"
    INCLUDE_DIRS "."
    REQUIRES freertos esp_timer esp_log esp_wifi
)
