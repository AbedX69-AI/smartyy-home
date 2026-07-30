idf_component_register(
    SRCS "video_streamer.cpp"
    INCLUDE_DIRS "."
    REQUIRES camera esp_http_server esp_timer
)
