idf_component_register(
    SRCS "pwm_dimmer.cpp"
    INCLUDE_DIRS "."
    REQUIRES driver esp_log shared
)
