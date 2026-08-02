/**
 * Every enum has a name, every name is its own.
 *
 * These tables are only ever used in log lines, which is exactly why they rot:
 * nothing fails when they are wrong, someone just spends an afternoon chasing
 * the wrong device type. The compiler already guards the half that matters —
 * the switches carry no `default:`, so -Wswitch catches a missing arm. What it
 * cannot catch is a copy-pasted arm that returns a neighbour's name, and that
 * is the failure that actually misleads a reader.
 *
 * So the properties here are: nothing is empty, nothing is null, and within
 * one table no two values share a name.
 */
#include <cstring>
#include <string>
#include <vector>

#include "unity.h"

#include "protocol_packet.h"
#include "protocol_types.h"

void setUp(void) {}
void tearDown(void) {}

/** Assert every name is non-empty and unique within its table. */
static void checkDistinct(const char* table, const std::vector<const char*>& names) {
    for (size_t i = 0; i < names.size(); i++) {
        if (names[i] == nullptr || names[i][0] == '\0') {
            char msg[96];
            std::snprintf(msg, sizeof(msg), "%s: entry %u has no name", table,
                          static_cast<unsigned>(i));
            TEST_FAIL_MESSAGE(msg);
        }
        for (size_t j = i + 1; j < names.size(); j++) {
            if (std::strcmp(names[i], names[j]) == 0) {
                char msg[128];
                std::snprintf(msg, sizeof(msg), "%s: entries %u and %u are both '%s'", table,
                              static_cast<unsigned>(i), static_cast<unsigned>(j), names[i]);
                TEST_FAIL_MESSAGE(msg);
            }
        }
    }
}

static void test_every_device_type_has_a_distinct_name(void) {
    const DeviceType types[] = {
            DeviceType::UNKNOWN,         DeviceType::LIGHT,
            DeviceType::SENSOR,          DeviceType::SWITCH,
            DeviceType::OUTLET,          DeviceType::THERMOSTAT,
            DeviceType::GARAGE_DOOR,     DeviceType::LOCK,
            DeviceType::CAMERA,          DeviceType::SPEAKER,
            DeviceType::BLINDS,          DeviceType::FAN,
            DeviceType::HEATER,          DeviceType::HUMIDIFIER,
            DeviceType::DOORBELL,        DeviceType::ROOM_CONTROLLER,
            DeviceType::MAIN_CONTROLLER,
    };
    std::vector<const char*> names;
    for (DeviceType t : types) {
        names.push_back(deviceTypeName(t));
    }
    checkDistinct("DeviceType", names);
}

static void test_every_transport_has_a_distinct_name(void) {
    std::vector<const char*> names;
    for (uint8_t i = 0; i < static_cast<uint8_t>(Transport::COUNT); i++) {
        names.push_back(transportName(static_cast<Transport>(i)));
    }
    checkDistinct("Transport", names);
}

static void test_every_ack_status_has_a_distinct_name(void) {
    const AckStatus all[] = {
            AckStatus::OK,         AckStatus::FAIL,          AckStatus::UNKNOWN_FN,
            AckStatus::BUSY,       AckStatus::NOT_SUPPORTED, AckStatus::BAD_PARAMS,
            AckStatus::WRONG_TYPE, AckStatus::UNAUTHORISED,
    };
    std::vector<const char*> names;
    for (AckStatus s : all) {
        names.push_back(ackStatusName(s));
    }
    checkDistinct("AckStatus", names);
}

static void test_every_parse_result_has_a_distinct_name(void) {
    const ProtoParse all[] = {
            ProtoParse::OK,          ProtoParse::TOO_SHORT,    ProtoParse::BAD_MAGIC,
            ProtoParse::BAD_VERSION, ProtoParse::UNKNOWN_TYPE, ProtoParse::LENGTH_MISMATCH,
    };
    std::vector<const char*> names;
    for (ProtoParse r : all) {
        names.push_back(protoParseName(r));
    }
    checkDistinct("ProtoParse", names);
}

/**
 * Function codes are namespaced per device type, so the same byte means
 * different things to a light and a lock. Each table is checked on its own;
 * across tables collisions are the whole point.
 */
static void checkFunctionTable(const char* label, DeviceType type,
                               const std::vector<uint8_t>& codes) {
    std::vector<const char*> names;
    for (uint8_t fn : codes) {
        names.push_back(functionName(type, fn));
    }
    checkDistinct(label, names);
}

static void test_every_function_code_has_a_distinct_name_within_its_type(void) {
    checkFunctionTable("FnLight", DeviceType::LIGHT,
                       {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08});
    checkFunctionTable("FnSensor", DeviceType::SENSOR,
                       {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x10, 0x11, 0x12});
    checkFunctionTable("FnSwitch", DeviceType::SWITCH, {0x01, 0x02, 0x03});
    checkFunctionTable("FnOutlet", DeviceType::OUTLET, {0x01, 0x02, 0x03, 0x04});
    checkFunctionTable("FnThermostat", DeviceType::THERMOSTAT, {0x01, 0x02});
    checkFunctionTable("FnGarage", DeviceType::GARAGE_DOOR, {0x01, 0x02, 0x03});
    checkFunctionTable("FnLock", DeviceType::LOCK, {0x01, 0x02});
    checkFunctionTable("FnCamera", DeviceType::CAMERA, {0x01, 0x02, 0x03});
    checkFunctionTable("FnSpeaker", DeviceType::SPEAKER, {0x01, 0x02, 0x03});
    checkFunctionTable("FnBlinds", DeviceType::BLINDS, {0x01, 0x02, 0x03, 0x04});
    checkFunctionTable("FnFan", DeviceType::FAN, {0x01, 0x02, 0x03});
    checkFunctionTable("FnDoorbell", DeviceType::DOORBELL,
                       {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x10, 0x11});
    checkFunctionTable("FnController", DeviceType::MAIN_CONTROLLER, {0x01, 0x02, 0x03, 0x04, 0x05});
    checkFunctionTable("FnController/room", DeviceType::ROOM_CONTROLLER,
                       {0x01, 0x02, 0x03, 0x04, 0x05});
}

static void test_universal_codes_outrank_the_per_type_table(void) {
    /* 0xE0-0xFF mean the same thing to every device. A light must not report
     * REBOOT as one of its own function codes. */
    const uint8_t common[] = {
            static_cast<uint8_t>(FnCommon::PING),
            static_cast<uint8_t>(FnCommon::REBOOT),
            static_cast<uint8_t>(FnCommon::FACTORY_RESET),
            static_cast<uint8_t>(FnCommon::QUERY_STATE),
            static_cast<uint8_t>(FnCommon::STATE_RESPONSE),
            static_cast<uint8_t>(FnCommon::PAIR_DEVICE),
    };
    for (uint8_t fn : common) {
        const char* as_light = functionName(DeviceType::LIGHT, fn);
        const char* as_lock  = functionName(DeviceType::LOCK, fn);
        TEST_ASSERT_NOT_NULL(as_light);
        TEST_ASSERT_EQUAL_STRING(as_light, as_lock);
    }
    checkDistinct(
            "FnCommon",
            {functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::PING)),
             functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::IDENTIFY)),
             functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::REBOOT)),
             functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::FACTORY_RESET)),
             functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::SET_NAME)),
             functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::OTA_CHECK)),
             functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::WAKE_POLL)),
             functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::SUPPRESS_BEAT)),
             functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::RESUME_BEAT)),
             functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::PAIR_DEVICE)),
             functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::QUERY_STATE)),
             functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::STATE_RESPONSE))});
}

static void test_an_unrecognised_code_still_returns_a_printable_name(void) {
    /* Logging must not crash on a frame from a newer firmware. */
    TEST_ASSERT_NOT_NULL(functionName(DeviceType::LIGHT, 0x7F));
    TEST_ASSERT_NOT_NULL(functionName(DeviceType::UNKNOWN, 0x01));
    TEST_ASSERT_NOT_NULL(deviceTypeName(static_cast<DeviceType>(0x7E)));
    TEST_ASSERT_NOT_NULL(ackStatusName(static_cast<AckStatus>(0x7E)));
    TEST_ASSERT_NOT_NULL(transportName(Transport::COUNT));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_every_device_type_has_a_distinct_name);
    RUN_TEST(test_every_transport_has_a_distinct_name);
    RUN_TEST(test_every_ack_status_has_a_distinct_name);
    RUN_TEST(test_every_parse_result_has_a_distinct_name);
    RUN_TEST(test_every_function_code_has_a_distinct_name_within_its_type);
    RUN_TEST(test_universal_codes_outrank_the_per_type_table);
    RUN_TEST(test_an_unrecognised_code_still_returns_a_printable_name);
    return UNITY_END();
}
