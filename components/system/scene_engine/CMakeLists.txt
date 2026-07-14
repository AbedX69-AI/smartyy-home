idf_component_register(
    SRCS "scene_engine.cpp"
    INCLUDE_DIRS "."
    REQUIRES freertos device_registry message_protocol
)
