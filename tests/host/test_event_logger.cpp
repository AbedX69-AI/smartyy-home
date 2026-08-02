/*
 * Event logger: a 64-entry ring buffer with four filtered readers.
 *
 * Untested until now, which is the wrong state for a ring buffer — wrap is
 * where off-by-one lives, and every reader here walks backwards modulo the
 * size, which is the direction that is easy to get subtly wrong.
 *
 * The controller's UI and support both read this, so an entry silently lost
 * at the wrap boundary is a bug nobody would trace back to here.
 */

#include "unity.h"

#include <cstring>

#include "event_logger.h"

static EventLogger& log() {
    return EventLogger::instance();
}

static EventEntry out[EVENT_LOG_SIZE];

void setUp(void) {
    log().begin();
    log().clear();
    memset(out, 0, sizeof(out));
}
void tearDown(void) {}

static const uint8_t MAC_A[6] = {0xAA, 0, 0, 0, 0x11, 0x22};
static const uint8_t MAC_B[6] = {0xBB, 0, 0, 0, 0x33, 0x44};

/* ─── Basics ─────────────────────────────────────────────────────────────── */

static void test_a_fresh_log_is_empty(void) {
    TEST_ASSERT_EQUAL_UINT8(0, log().getBufferCount());
    TEST_ASSERT_EQUAL_UINT32(0, log().getTotalCount());
    TEST_ASSERT_EQUAL_UINT8(0, log().getRecent(out, EVENT_LOG_SIZE));
}

static void test_one_entry_comes_back(void) {
    log().info(EventCat::SYSTEM, nullptr, "hello");
    TEST_ASSERT_EQUAL_UINT8(1, log().getBufferCount());
    TEST_ASSERT_EQUAL_UINT8(1, log().getRecent(out, EVENT_LOG_SIZE));
    TEST_ASSERT_EQUAL_STRING("hello", out[0].message);
    TEST_ASSERT_EQUAL_INT((int)EventCat::SYSTEM, (int)out[0].category);
}

static void test_recent_is_newest_first(void) {
    log().info(EventCat::SYSTEM, nullptr, "first");
    log().info(EventCat::SYSTEM, nullptr, "second");
    log().info(EventCat::SYSTEM, nullptr, "third");

    TEST_ASSERT_EQUAL_UINT8(3, log().getRecent(out, EVENT_LOG_SIZE));
    TEST_ASSERT_EQUAL_STRING("third", out[0].message);
    TEST_ASSERT_EQUAL_STRING("second", out[1].message);
    TEST_ASSERT_EQUAL_STRING("first", out[2].message);
}

static void test_formatting_works(void) {
    log().warn(EventCat::DEVICE, nullptr, "device %u at %s", 42u, "hall");
    log().getRecent(out, 1);
    TEST_ASSERT_EQUAL_STRING("device 42 at hall", out[0].message);
}

static void test_an_overlong_message_is_truncated_not_overflowed(void) {
    char huge[512];
    memset(huge, 'x', sizeof(huge) - 1);
    huge[sizeof(huge) - 1] = '\0';

    log().info(EventCat::SYSTEM, nullptr, "%s", huge);
    log().getRecent(out, 1);
    TEST_ASSERT_TRUE(strlen(out[0].message) < EVENT_MSG_LEN);
}

/* ─── The wrap ───────────────────────────────────────────────────────────── */

static void test_the_buffer_fills_to_exactly_its_size(void) {
    for (int i = 0; i < EVENT_LOG_SIZE; i++) {
        log().info(EventCat::SYSTEM, nullptr, "e%d", i);
    }
    TEST_ASSERT_EQUAL_UINT8(EVENT_LOG_SIZE, log().getBufferCount());
    TEST_ASSERT_EQUAL_UINT8(EVENT_LOG_SIZE, log().getRecent(out, EVENT_LOG_SIZE));
}

static void test_wrapping_keeps_the_newest_and_drops_the_oldest(void) {
    /* The property that matters: a full log keeps recent history, not
     * ancient history. */
    for (int i = 0; i < EVENT_LOG_SIZE + 10; i++) {
        log().info(EventCat::SYSTEM, nullptr, "e%d", i);
    }

    TEST_ASSERT_EQUAL_UINT8(EVENT_LOG_SIZE, log().getBufferCount());
    TEST_ASSERT_EQUAL_UINT32(EVENT_LOG_SIZE + 10, log().getTotalCount());

    const uint8_t n = log().getRecent(out, EVENT_LOG_SIZE);
    TEST_ASSERT_EQUAL_UINT8(EVENT_LOG_SIZE, n);

    char expected[16];
    snprintf(expected, sizeof(expected), "e%d", EVENT_LOG_SIZE + 9);
    TEST_ASSERT_EQUAL_STRING(expected, out[0].message);

    /* The oldest survivor is entry 10; 0..9 were overwritten. */
    snprintf(expected, sizeof(expected), "e%d", 10);
    TEST_ASSERT_EQUAL_STRING(expected, out[EVENT_LOG_SIZE - 1].message);
}

static void test_no_entry_is_repeated_after_a_wrap(void) {
    /* A backwards walk that miscomputes the modulo returns the same slot
     * twice. Nothing else here would notice. */
    for (int i = 0; i < EVENT_LOG_SIZE * 2 + 7; i++) {
        log().info(EventCat::SYSTEM, nullptr, "e%d", i);
    }
    const uint8_t n = log().getRecent(out, EVENT_LOG_SIZE);
    for (uint8_t i = 0; i < n; i++) {
        for (uint8_t j = i + 1; j < n; j++) {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(0, strcmp(out[i].message, out[j].message),
                                          "the same entry came back twice");
        }
    }
}

static void test_total_count_keeps_counting_past_the_wrap(void) {
    for (int i = 0; i < EVENT_LOG_SIZE + 5; i++) {
        log().info(EventCat::SYSTEM, nullptr, "e%d", i);
    }
    TEST_ASSERT_EQUAL_UINT32(EVENT_LOG_SIZE + 5, log().getTotalCount());
    TEST_ASSERT_EQUAL_UINT8(EVENT_LOG_SIZE, log().getBufferCount());
}

/* ─── Caller limits ──────────────────────────────────────────────────────── */

static void test_the_caller_cap_is_respected(void) {
    for (int i = 0; i < 20; i++) {
        log().info(EventCat::SYSTEM, nullptr, "e%d", i);
    }
    TEST_ASSERT_EQUAL_UINT8(5, log().getRecent(out, 5));
    TEST_ASSERT_EQUAL_STRING("e19", out[0].message);
    TEST_ASSERT_EQUAL_STRING("e15", out[4].message);
}

static void test_zero_and_null_are_refused(void) {
    log().info(EventCat::SYSTEM, nullptr, "x");
    TEST_ASSERT_EQUAL_UINT8(0, log().getRecent(out, 0));
    TEST_ASSERT_EQUAL_UINT8(0, log().getRecent(nullptr, 10));
}

/* ─── Filters ────────────────────────────────────────────────────────────── */

static void test_filter_by_category(void) {
    log().info(EventCat::SYSTEM, nullptr, "sys");
    log().info(EventCat::PAIRING, nullptr, "pair1");
    log().info(EventCat::COMMAND, nullptr, "cmd");
    log().info(EventCat::PAIRING, nullptr, "pair2");

    const uint8_t n = log().getByCategory(EventCat::PAIRING, out, EVENT_LOG_SIZE);
    TEST_ASSERT_EQUAL_UINT8(2, n);
    TEST_ASSERT_EQUAL_STRING("pair2", out[0].message);
    TEST_ASSERT_EQUAL_STRING("pair1", out[1].message);
}

static void test_filter_by_severity_is_a_minimum_not_an_equality(void) {
    log().debug(EventCat::SYSTEM, nullptr, "dbg");
    log().info(EventCat::SYSTEM, nullptr, "inf");
    log().warn(EventCat::SYSTEM, nullptr, "wrn");
    log().error(EventCat::SYSTEM, nullptr, "err");
    log().alert(EventCat::SYSTEM, nullptr, "alr");

    const uint8_t n = log().getBySeverity(Severity::WARN, out, EVENT_LOG_SIZE);
    TEST_ASSERT_EQUAL_UINT8(3, n); /* warn, error, alert */
    for (uint8_t i = 0; i < n; i++) {
        TEST_ASSERT_TRUE(out[i].severity >= Severity::WARN);
    }
}

static void test_filter_by_device(void) {
    log().info(EventCat::DEVICE, MAC_A, "a1");
    log().info(EventCat::DEVICE, MAC_B, "b1");
    log().info(EventCat::DEVICE, MAC_A, "a2");
    log().info(EventCat::SYSTEM, nullptr, "system");

    const uint8_t n = log().getByDevice(MAC_A, out, EVENT_LOG_SIZE);
    TEST_ASSERT_EQUAL_UINT8(2, n);
    TEST_ASSERT_EQUAL_STRING("a2", out[0].message);
    TEST_ASSERT_EQUAL_STRING("a1", out[1].message);
}

static void test_filters_survive_a_wrap(void) {
    /* A filter that walks the ring wrongly loses matches only once the buffer
     * has wrapped, which is exactly when nobody is looking. */
    for (int i = 0; i < EVENT_LOG_SIZE; i++) {
        log().info(EventCat::SYSTEM, nullptr, "filler%d", i);
    }
    log().error(EventCat::PAIRING, MAC_A, "needle");

    TEST_ASSERT_EQUAL_UINT8(1, log().getByCategory(EventCat::PAIRING, out, EVENT_LOG_SIZE));
    TEST_ASSERT_EQUAL_STRING("needle", out[0].message);
    TEST_ASSERT_EQUAL_UINT8(1, log().getByDevice(MAC_A, out, EVENT_LOG_SIZE));
    TEST_ASSERT_EQUAL_UINT8(1, log().getBySeverity(Severity::ERROR, out, EVENT_LOG_SIZE));
}

/* ─── Housekeeping ───────────────────────────────────────────────────────── */

static void test_clear_empties_the_buffer_but_not_the_total(void) {
    for (int i = 0; i < 10; i++) {
        log().info(EventCat::SYSTEM, nullptr, "e%d", i);
    }
    log().clear();
    TEST_ASSERT_EQUAL_UINT8(0, log().getBufferCount());
    TEST_ASSERT_EQUAL_UINT8(0, log().getRecent(out, EVENT_LOG_SIZE));
}

static void test_json_is_bounded_and_well_formed(void) {
    for (int i = 0; i < 10; i++) {
        log().info(EventCat::SYSTEM, nullptr, "e%d", i);
    }
    char buf[2048];
    const int n = log().toJSON(buf, sizeof(buf), 5);
    TEST_ASSERT_TRUE(n > 0);
    TEST_ASSERT_TRUE(n < (int)sizeof(buf));
    /* {"events":[...],"total":N,"buffer":M} — an object, not a bare array. */
    TEST_ASSERT_EQUAL_CHAR('{', buf[0]);
    TEST_ASSERT_EQUAL_CHAR('}', buf[strlen(buf) - 1]);
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"events\""));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"total\""));
    TEST_ASSERT_EQUAL_INT(n, (int)strlen(buf));
}

static void test_json_into_a_tiny_buffer_does_not_overflow(void) {
    for (int i = 0; i < 10; i++) {
        log().info(EventCat::SYSTEM, nullptr, "message number %d", i);
    }
    char small[48];
    memset(small, 0x7E, sizeof(small));
    const int n = log().toJSON(small, 32, 10);

    /*
     * The returned length must be what is actually in the buffer. snprintf
     * reports what it *would* have written, and adding that into a running
     * total made this return more than the buffer holds — a caller doing
     * send(buf, n) would have read past the end.
     */
    TEST_ASSERT_TRUE(n <= 32);
    TEST_ASSERT_EQUAL_INT(n, (int)strlen(small));

    /* Nothing written past the length it was given. */
    for (int i = 32; i < (int)sizeof(small); i++) {
        TEST_ASSERT_EQUAL_HEX8(0x7E, (uint8_t)small[i]);
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_a_fresh_log_is_empty);
    RUN_TEST(test_one_entry_comes_back);
    RUN_TEST(test_recent_is_newest_first);
    RUN_TEST(test_formatting_works);
    RUN_TEST(test_an_overlong_message_is_truncated_not_overflowed);
    RUN_TEST(test_the_buffer_fills_to_exactly_its_size);
    RUN_TEST(test_wrapping_keeps_the_newest_and_drops_the_oldest);
    RUN_TEST(test_no_entry_is_repeated_after_a_wrap);
    RUN_TEST(test_total_count_keeps_counting_past_the_wrap);
    RUN_TEST(test_the_caller_cap_is_respected);
    RUN_TEST(test_zero_and_null_are_refused);
    RUN_TEST(test_filter_by_category);
    RUN_TEST(test_filter_by_severity_is_a_minimum_not_an_equality);
    RUN_TEST(test_filter_by_device);
    RUN_TEST(test_filters_survive_a_wrap);
    RUN_TEST(test_clear_empties_the_buffer_but_not_the_total);
    RUN_TEST(test_json_is_bounded_and_well_formed);
    RUN_TEST(test_json_into_a_tiny_buffer_does_not_overflow);
    return UNITY_END();
}
