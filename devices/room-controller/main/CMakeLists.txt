idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        gc9a01 epaper ssd1306 pca9548a
        encoder button buzzer shared
        device_runtime registry modes automation room_controller heartbeat
)
