idf_component_register(
    SRCS "provision_portal.cpp"
    INCLUDE_DIRS "."
    REQUIRES freertos esp_wifi esp_http_server esp_netif esp_event device_registry config_store room_registry
)
