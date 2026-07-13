idf_component_register(
    SRCS "room_registry.cpp"
    INCLUDE_DIRS "."
    REQUIRES esp_log freertos device_registry message_protocol config_store
)
