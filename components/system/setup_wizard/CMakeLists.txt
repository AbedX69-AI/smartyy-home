idf_component_register(
    SRCS "setup_wizard.cpp"
    INCLUDE_DIRS "."
    REQUIRES freertos config_store registry protocol lvgl
)
