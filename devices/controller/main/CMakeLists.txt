idf_component_register(
    SRCS "main.cpp" "web_api.cpp"
    INCLUDE_DIRS "."
    REQUIRES driver esp_wifi esp_event esp_netif nvs_flash esp_timer esp_http_server
            ili9341 xpt2046 epaper ssd1306 pca9548a encoder button touch buzzer
            config_store protocol registry pairing heartbeat device_runtime
            modes automation room_controller event_logger notify setup_wizard
            cloud_relay
            shared lvgl
)
