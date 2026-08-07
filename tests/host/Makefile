# Host-side firmware unit tests (Unity) — no ESP toolchain needed.
#
#   make          build + run all suites
#   make build    build only
#   make clean
#
# Replaces the flash-and-look manual harnesses in examples/ for the pure-logic
# protocol v2 components.

CXX      ?= g++
CC       ?= gcc
BUILD    := build
COMP     := ../../components/system

CPPFLAGS := -I stubs -I vendor/unity \
            -I $(COMP)/protocol -I $(COMP)/registry -I $(COMP)/pairing -I $(COMP)/heartbeat -I $(COMP)/modes -I $(COMP)/room_controller -I $(COMP)/automation -I $(COMP)/device_runtime -I $(COMP)/doorbell -I $(COMP)/motion_detector -I $(COMP)/event_logger -I $(COMP)/config_store -I $(COMP)/notify -I $(COMP)/sleep_manager -I ../../components/wireless/cloud_relay -I ../../components/wireless/secure_channel \
            -DUNITY_INCLUDE_DOUBLE -DTEST_QUIET -DDEVICE_RUNTIME_HAS_ESPNOW=0
CXXFLAGS := -std=gnu++17 -g -O0 -Wall -Wno-unused-parameter
CFLAGS   := -std=gnu11  -g -O0 -Wall

# Track header dependencies.
#
# Without this, `make` after editing a header rebuilds nothing and reruns the
# previous binaries: green tests against code that is no longer there. It is
# worst for the parsers and stubs that live entirely in headers, where every
# suite would keep testing the old version indefinitely — and it silently
# invalidated a round of mutation testing, which reported a real check as weak
# because the mutated header never reached the binary.
DEPFLAGS := -MMD -MP
CXXFLAGS += $(DEPFLAGS)
CFLAGS   += $(DEPFLAGS)

# `make coverage` rebuilds with instrumentation and reports what the suites
# actually reach. Kept off the normal build: --coverage roughly doubles build
# time and leaves .gcda files everywhere.
ifdef COVERAGE
CXXFLAGS += --coverage
CFLAGS   += --coverage
LDFLAGS  += --coverage
endif

COMMON_OBJS := $(BUILD)/esp_stubs.o $(BUILD)/unity.o $(BUILD)/config_store_stub.o \
               $(BUILD)/protocol.o $(BUILD)/protocol_types.o $(BUILD)/device_identity.o \
               $(BUILD)/device_directory.o $(BUILD)/room_directory.o \
               $(BUILD)/pairing.o $(BUILD)/install_code.o $(BUILD)/heartbeat.o $(BUILD)/room_modes.o \
               $(BUILD)/room_controller.o $(BUILD)/automation.o \
               $(BUILD)/device_runtime.o \
               $(BUILD)/doorbell.o $(BUILD)/motion_detector.o \
               $(BUILD)/event_logger.o

SUITES := test_protocol_v2 test_registry test_pairing test_heartbeat test_modes \
          test_encoder_velocity test_room_controller test_automation test_device_runtime \
          test_doorbell test_motion_detector test_cloud_relay test_event_logger \
          test_config_store test_names test_notify test_sleep_manager test_install_code test_replay_window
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

$(BUILD)/event_logger.o: $(COMP)/event_logger/event_logger.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/doorbell.o: $(COMP)/doorbell/doorbell.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/motion_detector.o: $(COMP)/motion_detector/motion_detector.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/pairing.o: $(COMP)/pairing/pairing.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

# install_code is free of ESP-IDF on purpose: the SHA-256 and HMAC in it are
# written out rather than called out to mbedTLS precisely so they can be run
# here and checked against the published vectors.
$(BUILD)/install_code.o: $(COMP)/pairing/install_code.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

CODE_OBJS := $(BUILD)/unity.o $(BUILD)/install_code.o

# The anti-replay table, tested apart from the AES around it. mbedTLS is
# already trusted and tested upstream; the ordering logic here is ours, and it
# is where a fail-open sat unnoticed because SecureChannel is stubbed in every
# other suite and its real code had never run.
$(BUILD)/replay_window.o: ../../components/wireless/secure_channel/replay_window.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

REPLAY_OBJS := $(BUILD)/unity.o $(BUILD)/replay_window.o

$(BUILD)/test_replay_window: test_replay_window.cpp $(REPLAY_OBJS)
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(REPLAY_OBJS) $(LDFLAGS) -o $@

$(BUILD)/test_install_code: test_install_code.cpp $(CODE_OBJS)
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(CODE_OBJS) $(LDFLAGS) -o $@

# test_config_store is the one suite that links the REAL ConfigStore, against
# a stubbed NVS. Every other suite uses the hand-written in-memory stub, so the
# two cannot be in the same binary — hence its own object set and link rule.
CONFIG_OBJS := $(BUILD)/esp_stubs.o $(BUILD)/unity.o \
               $(BUILD)/config_store.o $(BUILD)/nvs_stub.o

# The real config_store.h must win over stubs/config_store.h, so its directory
# comes first on the include path for this suite only. Everything else still
# gets the stub, which is what makes the two coexist.
CONFIG_CPPFLAGS := -I $(COMP)/config_store -I stubs -I vendor/unity \
                   -DUNITY_INCLUDE_DOUBLE -DTEST_QUIET

$(BUILD)/config_store.o: $(COMP)/config_store/config_store.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CONFIG_CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/nvs_stub.o: stubs/nvs_stub.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CONFIG_CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/test_config_store: test_config_store.cpp $(CONFIG_OBJS)
	@mkdir -p $(BUILD)
	$(CXX) $(CONFIG_CPPFLAGS) $(CXXFLAGS) $< $(CONFIG_OBJS) $(LDFLAGS) -o $@

# ConfigStore is stubbed in-memory rather than dragging in NVS.
$(BUILD)/config_store_stub.o: stubs/config_store_stub.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

# Notify draws through LVGL, so LVGL is stubbed rather than the queue logic
# being lifted out into a testable copy. What runs here is what ships.
$(BUILD)/lvgl_stub.o: stubs/lvgl_stub.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/notify.o: $(COMP)/notify/notify.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

NOTIFY_OBJS := $(BUILD)/esp_stubs.o $(BUILD)/unity.o $(BUILD)/lvgl_stub.o $(BUILD)/notify.o

$(BUILD)/test_notify: test_notify.cpp $(NOTIFY_OBJS)
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(NOTIFY_OBJS) $(LDFLAGS) -o $@

# SleepManager needs esp_sleep stubbed so that esp_deep_sleep_start() returns.
# On a device it never does — which is exactly why the ordering around it is
# the part worth testing.
$(BUILD)/esp_sleep_stub.o: stubs/esp_sleep_stub.c
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/sleep_manager.o: $(COMP)/sleep_manager/sleep_manager.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

SLEEP_OBJS := $(BUILD)/esp_stubs.o $(BUILD)/unity.o $(BUILD)/esp_sleep_stub.o \
              $(BUILD)/sleep_manager.o

$(BUILD)/test_sleep_manager: test_sleep_manager.cpp $(SLEEP_OBJS)
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(SLEEP_OBJS) $(LDFLAGS) -o $@

$(BUILD)/test_%: test_%.cpp $(COMMON_OBJS)
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(COMMON_OBJS) $(LDFLAGS) -o $@

# Coverage over the components the suites actually exercise. Reports on
# components/system only: the hardware drivers are register writes with no
# host tests by design, and including them would bury the number that matters.
coverage:
	@$(MAKE) -s clean
	@$(MAKE) -s COVERAGE=1 run
	@command -v gcovr >/dev/null || { echo "gcovr missing: pip install gcovr"; exit 1; }
	@gcovr --root ../../components/system \
	       --exclude '.*/tests/.*' \
	       --gcov-ignore-parse-errors all \
	       $(BUILD)
	@# Leave no instrumented objects behind: a plain `make` afterwards would
	@# link them without --coverage and fail on __gcov_init.
	@$(MAKE) -s clean

# Generated by -MMD: one .d per object and per test binary, listing every
# header that went into it. Missing on the first build, hence the dash.
-include $(wildcard $(BUILD)/*.d)

clean:
	rm -rf $(BUILD)
	find . -name '*.gcda' -o -name '*.gcno' | xargs rm -f 2>/dev/null || true

.PHONY: all build run clean coverage
