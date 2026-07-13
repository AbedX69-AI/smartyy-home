idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES pwm_dimmer button buzzer device_registry config_store message_protocol provision_portal
            shared
)
