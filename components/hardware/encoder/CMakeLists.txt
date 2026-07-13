idf_component_register(
    SRCS "encoder.cpp"
    INCLUDE_DIRS "."
    REQUIRES driver esp_log esp_timer
)
