idf_component_register(
    SRCS "cloud_relay.cpp"
    INCLUDE_DIRS "."
    REQUIRES esp_http_client esp-tls esp_timer
)
