idf_component_register(
    SRCS "auto_pair.cpp"
    INCLUDE_DIRS "."
    REQUIRES freertos esp_timer device_registry message_protocol config_store
)
