idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES camera video_streamer nvs_flash esp_wifi
)
