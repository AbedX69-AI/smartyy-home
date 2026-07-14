idf_component_register(
    SRCS "main.cpp" "web_api.cpp"
    INCLUDE_DIRS "."
    REQUIRES driver esp_wifi esp_event esp_netif nvs_flash esp_timer esp_http_server
            ili9341 xpt2046 epaper ssd1306 pca9548a encoder button touch buzzer
            device_registry config_store message_protocol room_registry scene_engine scheduler event_logger auto_pair notify setup_wizard
            shared lvgl
)
