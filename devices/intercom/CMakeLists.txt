cmake_minimum_required(VERSION 3.16)

# Component search paths (repo layout: components/{hardware,system,wireless,shared})
set(EXTRA_COMPONENT_DIRS
    ../../components/shared
    ../../components/hardware
    ../../components/system
    ../../components/wireless
)

# Only build main + its dependency closure.
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(intercom)
