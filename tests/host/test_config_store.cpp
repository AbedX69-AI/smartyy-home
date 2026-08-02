/*
 * ConfigStore against a real (stubbed) NVS.
 *
 * Every other suite links a hand-written in-memory ConfigStore stub, so the
 * actual component had never been executed. What matters here is the
 * bounds-checked getter family: those overloads exist because a corrupt or
 * stale stored value once reached GPIO maths, and nothing verified they
 * actually bound anything.
 *
 * The stub in stubs/nvs.h reproduces the two error codes the code branches
 * on — NOT_FOUND and INVALID_LENGTH — which is what makes this worth doing
 * against the real component rather than a second stub.
 */

#include "unity.h"

#include <cstring>

#include "config_store.h"
#include "nvs.h"

static ConfigStore& cfg() {
    return ConfigStore::instance();
}

void setUp(void) {
    nvs_stub_reset();
    cfg().begin("test");
}
void tearDown(void) {}

/* ─── Round trips ────────────────────────────────────────────────────────── */

static void test_integers_round_trip(void) {
    TEST_ASSERT_EQUAL(ESP_OK, cfg().setU8("u8", 200));
    TEST_ASSERT_EQUAL(ESP_OK, cfg().setI8("i8", -100));
    TEST_ASSERT_EQUAL(ESP_OK, cfg().setU16("u16", 60000));
    TEST_ASSERT_EQUAL(ESP_OK, cfg().setI16("i16", -30000));
    TEST_ASSERT_EQUAL(ESP_OK, cfg().setU32("u32", 4000000000u));
    TEST_ASSERT_EQUAL(ESP_OK, cfg().setI32("i32", -2000000000));

    TEST_ASSERT_EQUAL_UINT8(200, cfg().getU8("u8", 0));
    TEST_ASSERT_EQUAL_INT8(-100, cfg().getI8("i8", 0));
    TEST_ASSERT_EQUAL_UINT16(60000, cfg().getU16("u16", 0));
    TEST_ASSERT_EQUAL_INT16(-30000, cfg().getI16("i16", 0));
    TEST_ASSERT_EQUAL_UINT32(4000000000u, cfg().getU32("u32", 0));
    TEST_ASSERT_EQUAL_INT32(-2000000000, cfg().getI32("i32", 0));
}

static void test_bool_round_trips_both_ways(void) {
    cfg().setBool("on", true);
    cfg().setBool("off", false);
    TEST_ASSERT_TRUE(cfg().getBool("on", false));
    TEST_ASSERT_FALSE(cfg().getBool("off", true));
}

static void test_a_missing_key_returns_the_default(void) {
    TEST_ASSERT_EQUAL_UINT8(42, cfg().getU8("nope", 42));
    TEST_ASSERT_EQUAL_UINT32(7, cfg().getU32("nope", 7));
    TEST_ASSERT_TRUE(cfg().getBool("nope", true));
    TEST_ASSERT_FALSE(cfg().getBool("nope", false));
}

static void test_strings_round_trip(void) {
    TEST_ASSERT_EQUAL(ESP_OK, cfg().setString("name", "Kitchen Light"));
    char buf[64];
    TEST_ASSERT_EQUAL(ESP_OK, cfg().getString("name", buf, sizeof(buf), "fallback"));
    TEST_ASSERT_EQUAL_STRING("Kitchen Light", buf);
}

static void test_a_missing_string_yields_the_default(void) {
    char buf[32];
    cfg().getString("absent", buf, sizeof(buf), "fallback");
    TEST_ASSERT_EQUAL_STRING("fallback", buf);
}

static void test_an_empty_string_is_stored_not_treated_as_absent(void) {
    cfg().setString("empty", "");
    char buf[16];
    cfg().getString("empty", buf, sizeof(buf), "fallback");
    TEST_ASSERT_EQUAL_STRING("", buf);
}

/* ─── The bounds-checked getters: the reason this file exists ────────────── */

static void test_an_in_range_value_passes_through(void) {
    cfg().setU8("pin", 17);
    TEST_ASSERT_EQUAL_UINT8(17, cfg().getU8("pin", 2, 0, 39));
}

static void test_an_out_of_range_value_is_replaced_by_the_default(void) {
    /* The exact scenario the overload was written for: a stale or corrupt
     * stored value that would otherwise flow into GPIO maths. */
    cfg().setU8("pin", 200);
    TEST_ASSERT_EQUAL_UINT8(2, cfg().getU8("pin", 2, 0, 39));
}

static void test_the_bounds_are_inclusive(void) {
    cfg().setU8("lo", 0);
    cfg().setU8("hi", 39);
    TEST_ASSERT_EQUAL_UINT8(0, cfg().getU8("lo", 9, 0, 39));
    TEST_ASSERT_EQUAL_UINT8(39, cfg().getU8("hi", 9, 0, 39));
}

static void test_one_past_each_bound_is_rejected(void) {
    cfg().setU8("over", 40);
    TEST_ASSERT_EQUAL_UINT8(9, cfg().getU8("over", 9, 0, 39));

    cfg().setU8("under", 4);
    TEST_ASSERT_EQUAL_UINT8(9, cfg().getU8("under", 9, 5, 39));
}

static void test_signed_bounds_handle_negatives(void) {
    /* An unsigned comparison here would let -50 through as a huge positive. */
    cfg().setI8("temp", -50);
    TEST_ASSERT_EQUAL_INT8(0, cfg().getI8("temp", 0, -20, 40));

    cfg().setI8("ok", -10);
    TEST_ASSERT_EQUAL_INT8(-10, cfg().getI8("ok", 0, -20, 40));
}

static void test_bounds_checking_across_every_width(void) {
    cfg().setU16("u16", 50000);
    TEST_ASSERT_EQUAL_UINT16(100, cfg().getU16("u16", 100, 0, 1000));

    cfg().setI16("i16", -30000);
    TEST_ASSERT_EQUAL_INT16(0, cfg().getI16("i16", 0, -100, 100));

    cfg().setU32("u32", 4000000000u);
    TEST_ASSERT_EQUAL_UINT32(60, cfg().getU32("u32", 60, 0, 86400));

    cfg().setI32("i32", -2000000000);
    TEST_ASSERT_EQUAL_INT32(0, cfg().getI32("i32", 0, -1000, 1000));
}

static void test_a_missing_key_still_returns_the_default_when_bounded(void) {
    /* The default is trusted even if it sits outside the range — the caller
     * chose it, and substituting something else would be worse. */
    TEST_ASSERT_EQUAL_UINT8(2, cfg().getU8("absent", 2, 0, 39));
}

/* ─── Overwrite and erase ────────────────────────────────────────────────── */

static void test_a_value_can_be_overwritten(void) {
    cfg().setU8("k", 1);
    cfg().setU8("k", 2);
    TEST_ASSERT_EQUAL_UINT8(2, cfg().getU8("k", 0));
}

static void test_erasing_a_key_restores_the_default(void) {
    cfg().setU8("k", 5);
    TEST_ASSERT_EQUAL(ESP_OK, cfg().eraseKey("k"));
    TEST_ASSERT_EQUAL_UINT8(99, cfg().getU8("k", 99));
}

static void test_erase_all_clears_everything(void) {
    cfg().setU8("a", 1);
    cfg().setU8("b", 2);
    TEST_ASSERT_EQUAL(ESP_OK, cfg().eraseAll());
    TEST_ASSERT_EQUAL_UINT8(0, cfg().getU8("a", 0));
    TEST_ASSERT_EQUAL_UINT8(0, cfg().getU8("b", 0));
}

/* ─── Type confusion ─────────────────────────────────────────────────────── */

static void test_reading_a_value_at_the_wrong_width_returns_the_default(void) {
    /* A firmware downgrade that reused a key for a different type must not
     * hand back reinterpreted bytes. */
    cfg().setU32("k", 4000000000u);
    TEST_ASSERT_EQUAL_UINT8(7, cfg().getU8("k", 7));
}

/* ─── Blobs ──────────────────────────────────────────────────────────────── */

static void test_blobs_round_trip(void) {
    const uint8_t in[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t out[8]      = {0};
    TEST_ASSERT_EQUAL(ESP_OK, cfg().setBlob("b", in, sizeof(in)));
    size_t len = sizeof(out);
    TEST_ASSERT_EQUAL(ESP_OK, cfg().getBlob("b", out, &len));
    TEST_ASSERT_EQUAL_UINT32(sizeof(in), len);
    TEST_ASSERT_EQUAL_MEMORY(in, out, sizeof(in));
}

static void test_a_blob_that_does_not_fit_is_refused(void) {
    const uint8_t in[16] = {0};
    cfg().setBlob("b", in, sizeof(in));

    uint8_t small[4];
    size_t len = sizeof(small);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, cfg().getBlob("b", small, &len));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_integers_round_trip);
    RUN_TEST(test_bool_round_trips_both_ways);
    RUN_TEST(test_a_missing_key_returns_the_default);
    RUN_TEST(test_strings_round_trip);
    RUN_TEST(test_a_missing_string_yields_the_default);
    RUN_TEST(test_an_empty_string_is_stored_not_treated_as_absent);
    RUN_TEST(test_an_in_range_value_passes_through);
    RUN_TEST(test_an_out_of_range_value_is_replaced_by_the_default);
    RUN_TEST(test_the_bounds_are_inclusive);
    RUN_TEST(test_one_past_each_bound_is_rejected);
    RUN_TEST(test_signed_bounds_handle_negatives);
    RUN_TEST(test_bounds_checking_across_every_width);
    RUN_TEST(test_a_missing_key_still_returns_the_default_when_bounded);
    RUN_TEST(test_a_value_can_be_overwritten);
    RUN_TEST(test_erasing_a_key_restores_the_default);
    RUN_TEST(test_erase_all_clears_everything);
    RUN_TEST(test_reading_a_value_at_the_wrong_width_returns_the_default);
    RUN_TEST(test_blobs_round_trip);
    RUN_TEST(test_a_blob_that_does_not_fit_is_refused);
    return UNITY_END();
}
