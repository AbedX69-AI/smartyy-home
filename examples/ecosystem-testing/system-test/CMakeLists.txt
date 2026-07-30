cmake_minimum_required(VERSION 3.16)

# Component search paths (repo layout: components/{hardware,system,wireless,shared}).
# The old list pointed at core/, input/, output/, display/ and friends, none of
# which exist any more, so this project could not have configured.
set(EXTRA_COMPONENT_DIRS
    ../../../components/shared
    ../../../components/hardware
    ../../../components/system
    ../../../components/wireless
)

# Only build main + its dependency closure.
set(COMPONENTS main)

# Role selection: -DSYS_TEST_ROLE=CONTROLLER | LIGHT | SENSOR (default LIGHT).
if(NOT DEFINED SYS_TEST_ROLE)
    set(SYS_TEST_ROLE "LIGHT")
endif()
if(NOT SYS_TEST_ROLE MATCHES "^(CONTROLLER|LIGHT|SENSOR)$")
    message(FATAL_ERROR "SYS_TEST_ROLE must be CONTROLLER, LIGHT or SENSOR (got '${SYS_TEST_ROLE}')")
endif()
add_compile_definitions(SYS_TEST_${SYS_TEST_ROLE})

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(system-test)

message(STATUS "system-test role: ${SYS_TEST_ROLE}")
