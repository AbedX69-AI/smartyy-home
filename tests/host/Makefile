# Host-side firmware unit tests (Unity) — no ESP toolchain needed.
#
#   make          build + run all suites
#   make build    build only
#   make clean
#
# Replaces the flash-and-look manual harnesses in examples/ for the pure-logic
# ecosystem components (message_protocol, device_registry, scene_engine).

CXX      ?= g++
CC       ?= gcc
BUILD    := build
COMP     := ../../components/system

CPPFLAGS := -I stubs -I vendor/unity \
            -I $(COMP)/message_protocol -I $(COMP)/device_registry -I $(COMP)/scene_engine \
            -I $(COMP)/protocol -I $(COMP)/registry -I $(COMP)/pairing -I $(COMP)/heartbeat -I $(COMP)/modes -I $(COMP)/room_controller -I $(COMP)/automation -I $(COMP)/device_runtime \
            -DUNITY_INCLUDE_DOUBLE -DTEST_QUIET -DDEVICE_RUNTIME_HAS_ESPNOW=0
CXXFLAGS := -std=gnu++17 -g -O0 -Wall -Wno-unused-parameter
CFLAGS   := -std=gnu11  -g -O0 -Wall

COMMON_OBJS := $(BUILD)/esp_stubs.o $(BUILD)/unity.o $(BUILD)/config_store_stub.o \
               $(BUILD)/message_protocol.o $(BUILD)/device_registry.o $(BUILD)/scene_engine.o \
               $(BUILD)/protocol.o $(BUILD)/protocol_types.o $(BUILD)/device_identity.o \
               $(BUILD)/device_directory.o $(BUILD)/room_directory.o \
               $(BUILD)/pairing.o $(BUILD)/heartbeat.o $(BUILD)/room_modes.o \
               $(BUILD)/room_controller.o $(BUILD)/automation.o \
               $(BUILD)/device_runtime.o

SUITES := test_message_protocol test_device_registry test_scene_engine \
          test_protocol_v2 test_registry test_pairing test_heartbeat test_modes test_encoder_velocity test_room_controller test_automation test_device_runtime
BINS   := $(SUITES:%=$(BUILD)/%)

all: run

build: $(BINS)

run: $(BINS)
	@rc=0; for b in $(BINS); do \
	    echo "── $$b ─────────────────────────────"; \
	    $$b || rc=1; \
	done; exit $$rc

$(BUILD)/unity.o: vendor/unity/unity.c
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/esp_stubs.o: stubs/esp_stubs.c
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/message_protocol.o: $(COMP)/message_protocol/message_protocol.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/device_registry.o: $(COMP)/device_registry/device_registry.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/scene_engine.o: $(COMP)/scene_engine/scene_engine.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

# --- protocol v2 -----------------------------------------------------------
$(BUILD)/protocol.o: $(COMP)/protocol/protocol.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/protocol_types.o: $(COMP)/protocol/protocol_types.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/device_identity.o: $(COMP)/protocol/device_identity.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/device_directory.o: $(COMP)/registry/device_directory.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/room_directory.o: $(COMP)/registry/room_directory.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/device_runtime.o: $(COMP)/device_runtime/device_runtime.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/automation.o: $(COMP)/automation/automation.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/room_controller.o: $(COMP)/room_controller/room_controller.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/room_modes.o: $(COMP)/modes/room_modes.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/heartbeat.o: $(COMP)/heartbeat/heartbeat.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/pairing.o: $(COMP)/pairing/pairing.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

# ConfigStore is stubbed in-memory rather than dragging in NVS.
$(BUILD)/config_store_stub.o: stubs/config_store_stub.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/test_%: test_%.cpp $(COMMON_OBJS)
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(COMMON_OBJS) -o $@

clean:
	rm -rf $(BUILD)

.PHONY: all build run clean
