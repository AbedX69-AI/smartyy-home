cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS
    ../../../components/shared
    ../../../components/core
    ../../../components/wireless
    ../../../components/input
    ../../../components/output
    ../../../components/display
    ../../../components/audio
    ../../../components/video
    ../../../components/camera
    ../../../components/intercom
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(test_inside_receiver)
