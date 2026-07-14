idf_component_register(
    SRCS "setup_wizard.cpp"
    INCLUDE_DIRS "."
    REQUIRES freertos device_registry config_store room_registry lvgl
)
