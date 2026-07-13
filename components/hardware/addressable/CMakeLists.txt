# =============================================================================
# ADDRESSABLE LED COMPONENT - CMakeLists.txt
# =============================================================================
#
# This file tells ESP-IDF how to build the addressable LED component.
#
# WHAT IS CMAKE?
#
# CMake is a build system generator. It reads these files and creates
# the actual build instructions (Makefiles, Ninja files, etc.).
#
# ESP-IDF uses CMake for all its projects.
#
# WHAT IS A COMPONENT?
#
# In ESP-IDF, a "component" is a reusable library. Your project can have
# multiple components, and components can depend on each other.
#
# Components live in the "components" folder of your project:
#     my_project/
#     ├── main/
#     │   └── main.c
#     └── components/
#         ├── addressable_led/    ← This component
#         │   ├── CMakeLists.txt  ← This file
#         │   ├── addressable_led.h
#         │   └── addressable_led.cpp
#         └── other_component/
#             └── ...
#
# =============================================================================

# idf_component_register() tells ESP-IDF about this component.
#
# SRCS:    Source files to compile (.c, .cpp)
# INCLUDE_DIRS: Folders to add to include path (for #include "...")
# REQUIRES: Other components this one depends on
#
# REQUIRES explanation:
#     driver - Provides GPIO, RMT, and other peripheral drivers
#     esp_log - Provides ESP_LOGI, ESP_LOGE, etc.
#
idf_component_register(
    SRCS
        "addressable_led.cpp"
    INCLUDE_DIRS
        "."
    REQUIRES
        driver
        esp_log
)

# =============================================================================
# USAGE IN YOUR PROJECT
# =============================================================================
#
# 1. Copy the addressable_led folder to your project's components/ folder
#
# 2. In your main code:
#
#     #include "addressable_led.h"
#     
#     void app_main(void) {
#         AddressableLED strip(GPIO_NUM_4, 60);
#         strip.init();
#         strip.setPixel(0, 255, 0, 0);
#         strip.show();
#     }
#
# 3. Build normally with: idf.py build
#
# =============================================================================
