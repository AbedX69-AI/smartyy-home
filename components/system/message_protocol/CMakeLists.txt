idf_component_register(
    SRCS "message_protocol.cpp"
    INCLUDE_DIRS "."
    REQUIRES esp_log freertos esp_timer secure_channel
)
