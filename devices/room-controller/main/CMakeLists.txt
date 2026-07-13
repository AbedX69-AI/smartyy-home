idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES gc9a01 epaper ssd1306 pca9548a encoder button buzzer
            device_registry config_store message_protocol room_registry scene_engine
            shared
)
