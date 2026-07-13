idf_component_register(
    SRCS "debug_dashboard.cpp"
    INCLUDE_DIRS "."
    REQUIRES 
        esp_wifi
        esp_event
        nvs_flash
        esp_http_server
)
