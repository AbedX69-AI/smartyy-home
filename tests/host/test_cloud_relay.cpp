/*
 * Parsing the cloud's relay batch.
 *
 * This is the only part of the relay with rules rather than plumbing, which is
 * why it is ESP-IDF-free and lives in a header. A parser that quietly returns
 * the wrong device UID would send someone's front door command to a lamp.
 */

#include "unity.h"

#include <cstring>

#include "cloud_relay_parse.h"

static RelayCommand out[RELAY_MAX_COMMANDS];

void setUp(void) {
    /* Not memset: brightness and position default to -1, meaning "the server
     * did not send this field". Zeroing the array would hand the parser 0
     * instead, and a test for an absent field would be checking against a
     * value the struct never really holds. */
    for (RelayCommand& c : out) {
        c = RelayCommand{};
    }
}
void tearDown(void) {}

/* ─── The shape the server actually sends ────────────────────────────────── */

static void test_a_single_command_parses(void) {
    const char* json =
            "{\"commands\":[{\"uid\":\"smartyy-ab12\",\"protocol_uid\":390,\"cmd\":\"ON\","
            "\"params\":{}}],"
            "\"truncated\":false}";
    TEST_ASSERT_EQUAL_UINT8(1, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_STRING("smartyy-ab12", out[0].uid);
    TEST_ASSERT_EQUAL_STRING("ON", out[0].cmd);
    TEST_ASSERT_EQUAL_INT32(-1, out[0].brightness);
}

static void test_several_commands_keep_their_order(void) {
    const char* json =
            "{\"commands\":["
            "{\"uid\":\"smartyy-aa\",\"protocol_uid\":392,\"cmd\":\"ON\",\"params\":{}},"
            "{\"uid\":\"smartyy-bb\",\"protocol_uid\":434,\"cmd\":\"OFF\",\"params\":{}},"
            "{\"uid\":\"smartyy-cc\",\"protocol_uid\":332,\"cmd\":\"TOGGLE\",\"params\":{}}"
            "],\"truncated\":false}";
    TEST_ASSERT_EQUAL_UINT8(3, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_STRING("smartyy-aa", out[0].uid);
    TEST_ASSERT_EQUAL_STRING("OFF", out[1].cmd);
    TEST_ASSERT_EQUAL_STRING("smartyy-cc", out[2].uid);
}

static void test_params_are_read_out_of_the_nested_object(void) {
    /* The nested params object is the thing most likely to break a naive
     * scanner: its closing brace comes before the element's. */
    const char* json =
            "{\"commands\":[{\"uid\":\"smartyy-ab12\",\"protocol_uid\":390,\"cmd\":\"SET_"
            "BRIGHTNESS\","
            "\"params\":{\"brightness\":40}}],\"truncated\":false}";
    TEST_ASSERT_EQUAL_UINT8(1, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_STRING("SET_BRIGHTNESS", out[0].cmd);
    TEST_ASSERT_EQUAL_INT32(40, out[0].brightness);
}

static void test_a_command_after_one_with_params_still_parses(void) {
    /* The regression that a naive parser produces: the element after a nested
     * object gets lost, or absorbs its neighbour. */
    const char* json =
            "{\"commands\":["
            "{\"uid\":\"smartyy-aa\",\"protocol_uid\":392,\"cmd\":\"SET_BRIGHTNESS\",\"params\":{"
            "\"brightness\":40}},"
            "{\"uid\":\"smartyy-bb\",\"protocol_uid\":434,\"cmd\":\"OFF\",\"params\":{}}"
            "],\"truncated\":false}";
    TEST_ASSERT_EQUAL_UINT8(2, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_STRING("smartyy-aa", out[0].uid);
    TEST_ASSERT_EQUAL_INT32(40, out[0].brightness);
    TEST_ASSERT_EQUAL_STRING("smartyy-bb", out[1].uid);
    TEST_ASSERT_EQUAL_STRING("OFF", out[1].cmd);
    TEST_ASSERT_EQUAL_INT32(-1, out[1].brightness);
}

/* ─── Nothing to do ──────────────────────────────────────────────────────── */

static void test_an_empty_batch_yields_nothing(void) {
    TEST_ASSERT_EQUAL_UINT8(
            0, relayParseBatch("{\"commands\":[],\"truncated\":false}", out, RELAY_MAX_COMMANDS));
}

static void test_malformed_input_relays_nothing(void) {
    /* A gateway that cannot understand the reply must do nothing rather than
     * guess. Guessing here means operating someone's house at random. */
    TEST_ASSERT_EQUAL_UINT8(0, relayParseBatch("not json at all", out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_UINT8(0, relayParseBatch("{\"commands\":", out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_UINT8(0, relayParseBatch("{}", out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_UINT8(0, relayParseBatch(nullptr, out, RELAY_MAX_COMMANDS));
}

static void test_an_element_missing_a_field_is_skipped(void) {
    const char* json =
            "{\"commands\":["
            "{\"cmd\":\"ON\",\"params\":{}},"         /* no uid */
            "{\"uid\":\"smartyy-bb\",\"params\":{}}," /* no cmd */
            "{\"uid\":\"smartyy-cc\",\"protocol_uid\":332,\"cmd\":\"OFF\",\"params\":{}}" /* fine */
            "],\"truncated\":false}";
    TEST_ASSERT_EQUAL_UINT8(1, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_STRING("smartyy-cc", out[0].uid);
}

/* ─── Bounds ─────────────────────────────────────────────────────────────── */

static void test_the_caller_cap_is_respected(void) {
    char json[4096];
    strcpy(json, "{\"commands\":[");
    for (int i = 0; i < 20; i++) {
        char element[80];
        snprintf(element, sizeof(element),
                 "%s{\"uid\":\"smartyy-%02d\",\"protocol_uid\":%d,\"cmd\":\"ON\","
                 "\"params\":{}}",
                 i ? "," : "", i, 256 + i);
        strcat(json, element);
    }
    strcat(json, "],\"truncated\":false}");

    TEST_ASSERT_EQUAL_UINT8(5, relayParseBatch(json, out, 5));
    TEST_ASSERT_EQUAL_STRING("smartyy-00", out[0].uid);
    TEST_ASSERT_EQUAL_STRING("smartyy-04", out[4].uid);
}

static void test_an_overlong_uid_does_not_overflow(void) {
    char json[512];
    snprintf(json, sizeof(json),
             "{\"commands\":[{\"uid\":\"%s\",\"cmd\":\"ON\",\"params\":{}}],\"truncated\":false}",
             "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    relayParseBatch(json, out, RELAY_MAX_COMMANDS);
    TEST_ASSERT_TRUE(strlen(out[0].uid) < RELAY_UID_LEN);
}

/* ─── Truncation ─────────────────────────────────────────────────────────── */

static void test_a_command_without_an_address_is_refused(void) {
    /*
     * The server skips devices with no protocol_uid rather than emitting them,
     * so this should never arrive. If it ever does, guessing an address would
     * operate the wrong device — refuse instead.
     */
    const char* json =
            "{\"commands\":[{\"uid\":\"smartyy-aa\",\"cmd\":\"ON\",\"params\":{}}],"
            "\"truncated\":false}";
    TEST_ASSERT_EQUAL_UINT8(0, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
}

static void test_an_out_of_range_address_is_refused(void) {
    /* Protocol UIDs are 16-bit. Anything else is a bug upstream. */
    const char* json =
            "{\"commands\":[{\"uid\":\"smartyy-aa\",\"protocol_uid\":70000,"
            "\"cmd\":\"ON\",\"params\":{}}],\"truncated\":false}";
    TEST_ASSERT_EQUAL_UINT8(0, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
}

static void test_the_address_is_carried_through(void) {
    const char* json =
            "{\"commands\":[{\"uid\":\"smartyy-aa\",\"protocol_uid\":322,"
            "\"cmd\":\"ON\",\"params\":{}}],\"truncated\":false}";
    TEST_ASSERT_EQUAL_UINT8(1, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_UINT16(322, out[0].protocol_uid);
}

static void test_truncated_is_read(void) {
    TEST_ASSERT_TRUE(relayBatchTruncated("{\"commands\":[],\"truncated\":true}"));
    TEST_ASSERT_FALSE(relayBatchTruncated("{\"commands\":[],\"truncated\":false}"));
    TEST_ASSERT_FALSE(relayBatchTruncated("{\"commands\":[]}"));
}

/* ─── Field helpers ──────────────────────────────────────────────────────── */

static void test_a_missing_field_is_distinguishable_from_an_empty_one(void) {
    char buf[16];
    TEST_ASSERT_FALSE(relayFindString("{\"other\":\"x\"}", "uid", buf, sizeof(buf)));
    TEST_ASSERT_TRUE(relayFindString("{\"uid\":\"\"}", "uid", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("", buf);
}

static void test_int_fields_fall_back_when_absent(void) {
    TEST_ASSERT_EQUAL_INT32(-1, relayFindInt("{\"a\":1}", "brightness", -1));
    TEST_ASSERT_EQUAL_INT32(0, relayFindInt("{\"brightness\":0}", "brightness", -1));
    TEST_ASSERT_EQUAL_INT32(100, relayFindInt("{\"brightness\":100}", "brightness", -1));
    TEST_ASSERT_EQUAL_INT32(-5, relayFindInt("{\"brightness\":-5}", "brightness", -1));
}

/* ─── The wider parameter set ────────────────────────────────────────────
 *
 * SET_RGB, SET_SPEED and SET_POSITION were added to the relay after an audit
 * found the phone app offering commands the controller could not carry out —
 * they were queued, relayed, and dropped, while the app reported success.
 */

static void test_a_fresh_command_reads_as_nothing_supplied(void) {
    /*
     * The parser overwrites every parameter on every element, so the member
     * initialisers never show up there — but they are what a default
     * constructed RelayCommand carries, and relayCommand() reads `< 0` as
     * "the server did not send this". If these defaulted to 0 the relay would
     * treat an untouched slot as an instruction: brightness 0, colour black,
     * blinds fully closed.
     */
    RelayCommand fresh;
    TEST_ASSERT_EQUAL_INT32(-1, fresh.brightness);
    TEST_ASSERT_EQUAL_INT32(-1, fresh.position);
    TEST_ASSERT_EQUAL_INT32(-1, fresh.speed);
    TEST_ASSERT_EQUAL_INT32(-1, fresh.r);
    TEST_ASSERT_EQUAL_INT32(-1, fresh.g);
    TEST_ASSERT_EQUAL_INT32(-1, fresh.b);
    TEST_ASSERT_EQUAL_UINT16(0, fresh.protocol_uid);
    TEST_ASSERT_EQUAL_STRING("", fresh.cmd);
    TEST_ASSERT_EQUAL_STRING("", fresh.uid);
}

static void test_an_rgb_colour_parses(void) {
    const char* json =
            "{\"commands\":[{\"uid\":\"smartyy-ab12\",\"protocol_uid\":390,"
            "\"cmd\":\"SET_RGB\",\"params\":{\"r\":255,\"g\":64,\"b\":0}}],"
            "\"truncated\":false}";
    TEST_ASSERT_EQUAL_UINT8(1, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_STRING("SET_RGB", out[0].cmd);
    TEST_ASSERT_EQUAL_INT32(255, out[0].r);
    TEST_ASSERT_EQUAL_INT32(64, out[0].g);
    TEST_ASSERT_EQUAL_INT32(0, out[0].b);
}

static void test_a_zero_channel_is_not_read_as_absent(void) {
    /* The whole reason these are signed. Pure blue has r=0 and g=0; if zero
     * meant "not sent" the relay would refuse to send the colour at all. */
    const char* json =
            "{\"commands\":[{\"uid\":\"u\",\"protocol_uid\":1,\"cmd\":\"SET_RGB\","
            "\"params\":{\"r\":0,\"g\":0,\"b\":255}}]}";
    TEST_ASSERT_EQUAL_UINT8(1, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_INT32(0, out[0].r);
    TEST_ASSERT_EQUAL_INT32(0, out[0].g);
    TEST_ASSERT_EQUAL_INT32(255, out[0].b);
}

static void test_a_partial_colour_leaves_the_missing_channel_absent(void) {
    /* The relay refuses these rather than defaulting the gap to zero, which
     * would quietly change the hue. The parser's job is only to report that
     * the field was not there. */
    const char* json =
            "{\"commands\":[{\"uid\":\"u\",\"protocol_uid\":1,\"cmd\":\"SET_RGB\","
            "\"params\":{\"r\":255,\"g\":64}}]}";
    TEST_ASSERT_EQUAL_UINT8(1, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_INT32(255, out[0].r);
    TEST_ASSERT_EQUAL_INT32(64, out[0].g);
    TEST_ASSERT_EQUAL_INT32(-1, out[0].b);
}

static void test_a_fan_speed_parses(void) {
    const char* json =
            "{\"commands\":[{\"uid\":\"u\",\"protocol_uid\":2,\"cmd\":\"SET_SPEED\","
            "\"params\":{\"speed\":3}}]}";
    TEST_ASSERT_EQUAL_UINT8(1, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_INT32(3, out[0].speed);
}

static void test_a_blind_position_parses(void) {
    /* `position` was parsed and tested long before anything read it — the
     * blinds relay path was started and abandoned. It is wired up now. */
    const char* json =
            "{\"commands\":[{\"uid\":\"u\",\"protocol_uid\":3,\"cmd\":\"SET_POSITION\","
            "\"params\":{\"position\":40}}]}";
    TEST_ASSERT_EQUAL_UINT8(1, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_INT32(40, out[0].position);
}

static void test_unrelated_parameters_stay_absent(void) {
    /* A brightness command must not arrive carrying a stale colour from the
     * struct's previous life in the array. */
    const char* json =
            "{\"commands\":[{\"uid\":\"u\",\"protocol_uid\":4,\"cmd\":\"SET_BRIGHTNESS\","
            "\"params\":{\"brightness\":40}}]}";
    TEST_ASSERT_EQUAL_UINT8(1, relayParseBatch(json, out, RELAY_MAX_COMMANDS));
    TEST_ASSERT_EQUAL_INT32(40, out[0].brightness);
    TEST_ASSERT_EQUAL_INT32(-1, out[0].r);
    TEST_ASSERT_EQUAL_INT32(-1, out[0].g);
    TEST_ASSERT_EQUAL_INT32(-1, out[0].b);
    TEST_ASSERT_EQUAL_INT32(-1, out[0].speed);
    TEST_ASSERT_EQUAL_INT32(-1, out[0].position);
}

static void test_a_mixed_batch_keeps_each_commands_parameters(void) {
    const char* json =
            "{\"commands\":["
            "{\"uid\":\"a\",\"protocol_uid\":1,\"cmd\":\"SET_RGB\","
            "\"params\":{\"r\":10,\"g\":20,\"b\":30}},"
            "{\"uid\":\"b\",\"protocol_uid\":2,\"cmd\":\"SET_SPEED\","
            "\"params\":{\"speed\":7}},"
            "{\"uid\":\"c\",\"protocol_uid\":3,\"cmd\":\"ON\",\"params\":{}}"
            "],\"truncated\":false}";
    TEST_ASSERT_EQUAL_UINT8(3, relayParseBatch(json, out, RELAY_MAX_COMMANDS));

    TEST_ASSERT_EQUAL_INT32(10, out[0].r);
    TEST_ASSERT_EQUAL_INT32(-1, out[0].speed);

    TEST_ASSERT_EQUAL_INT32(7, out[1].speed);
    TEST_ASSERT_EQUAL_INT32(-1, out[1].r);

    TEST_ASSERT_EQUAL_INT32(-1, out[2].r);
    TEST_ASSERT_EQUAL_INT32(-1, out[2].speed);
    TEST_ASSERT_EQUAL_INT32(-1, out[2].brightness);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_a_single_command_parses);
    RUN_TEST(test_several_commands_keep_their_order);
    RUN_TEST(test_params_are_read_out_of_the_nested_object);
    RUN_TEST(test_a_command_after_one_with_params_still_parses);
    RUN_TEST(test_an_empty_batch_yields_nothing);
    RUN_TEST(test_malformed_input_relays_nothing);
    RUN_TEST(test_an_element_missing_a_field_is_skipped);
    RUN_TEST(test_the_caller_cap_is_respected);
    RUN_TEST(test_an_overlong_uid_does_not_overflow);
    RUN_TEST(test_a_command_without_an_address_is_refused);
    RUN_TEST(test_an_out_of_range_address_is_refused);
    RUN_TEST(test_the_address_is_carried_through);
    RUN_TEST(test_truncated_is_read);
    RUN_TEST(test_a_missing_field_is_distinguishable_from_an_empty_one);
    RUN_TEST(test_int_fields_fall_back_when_absent);

    RUN_TEST(test_a_fresh_command_reads_as_nothing_supplied);
    RUN_TEST(test_an_rgb_colour_parses);
    RUN_TEST(test_a_zero_channel_is_not_read_as_absent);
    RUN_TEST(test_a_partial_colour_leaves_the_missing_channel_absent);
    RUN_TEST(test_a_fan_speed_parses);
    RUN_TEST(test_a_blind_position_parses);
    RUN_TEST(test_unrelated_parameters_stay_absent);
    RUN_TEST(test_a_mixed_batch_keeps_each_commands_parameters);
    return UNITY_END();
}
