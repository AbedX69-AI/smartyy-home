/**
 * Host-side Unity tests for the notification system.
 *
 * Notify is the component that tells someone standing in front of the panel
 * that a door opened or a command failed. It had no tests at all, and its
 * interesting parts are not the LVGL drawing — they are the ring buffer, the
 * one-at-a-time display rule, the auto-dismiss timer, and the history the web
 * dashboard reads. All of that is plain logic that a host can run.
 *
 * LVGL is stubbed (stubs/lvgl.h) rather than the logic being extracted into a
 * testable copy, so what runs here is the code that actually ships. The stub
 * counts live objects, which lets a leaked banner be an assertion instead of a
 * slow heap drain nobody notices for a week.
 */
#include <cstring>
#include <string>

#include "unity.h"

#include "lvgl.h"
#include "notify.h"

extern "C" void test_time_advance_us(int64_t us);
extern "C" int64_t test_time_next_epoch(void);

/* ─── Fixture ────────────────────────────────────────────────────────────── */

static Notify& n() {
    return Notify::instance();
}

static int g_push_calls;
static NotifyType g_push_type;
static char g_push_msg[128];

static void onWebPush(NotifyType type, const char* msg) {
    g_push_calls++;
    g_push_type = type;
    std::strncpy(g_push_msg, msg ? msg : "", sizeof(g_push_msg) - 1);
    g_push_msg[sizeof(g_push_msg) - 1] = '\0';
}

/**
 * Drain whatever is queued and dismiss whatever is showing.
 *
 * Notify is a singleton with no reset, so state leaks between tests unless it
 * is cleared deliberately. Draining costs one display duration per queued
 * item, which is why it steps the fake clock rather than looping on real time.
 */
static void drain() {
    for (int i = 0; i < NOTIFY_QUEUE * 3; i++) {
        n().update();
        test_time_advance_us(10LL * 1000 * 1000); /* well past any duration */
    }
    n().update();
}

void setUp(void) {
    /* Forward, never back: Notify latches _show_start_us when a banner goes up,
     * and a rewound clock leaves it in the future so the banner never
     * auto-dismisses again for the rest of the run. */
    test_time_next_epoch();
    n().begin();
    n().setDisplayDuration(4000);
    n().setWebPushCallback(nullptr);
    drain();
    lv_test_reset();
    g_push_calls  = 0;
    g_push_type   = NotifyType::INFO;
    g_push_msg[0] = '\0';
}

void tearDown(void) {}

/* ─── Queueing and display ───────────────────────────────────────────────── */

static void test_nothing_is_showing_before_anything_is_posted(void) {
    TEST_ASSERT_FALSE(n().isShowing());
    n().update();
    TEST_ASSERT_FALSE(n().isShowing());
}

static void test_a_notification_appears_on_the_next_update(void) {
    /* show() only queues. Nothing touches the display outside update(), which
     * is what lets it be called from an interrupt-ish context. */
    n().info("Kitchen light joined");
    TEST_ASSERT_FALSE(n().isShowing());

    n().update();
    TEST_ASSERT_TRUE(n().isShowing());
}

static void test_a_banner_carries_the_message(void) {
    n().warning("Sensor offline");
    n().update();

    /* The last object created is the message label. */
    TEST_ASSERT_EQUAL_STRING("Sensor offline", lv_test_last_created()->text);
}

static void test_each_severity_gets_its_own_colour(void) {
    const uint32_t seen[4] = {
            (n().info("a"), n().update(), lv_test_last_created()->parent->bg.hex),
            (drain(), n().success("b"), n().update(), lv_test_last_created()->parent->bg.hex),
            (drain(), n().warning("c"), n().update(), lv_test_last_created()->parent->bg.hex),
            (drain(), n().error("d"), n().update(), lv_test_last_created()->parent->bg.hex),
    };

    /* Colour is the only thing distinguishing a failure from a confirmation at
     * a glance, so four distinct values matter more than which four. */
    for (int i = 0; i < 4; i++) {
        for (int j = i + 1; j < 4; j++) {
            TEST_ASSERT_NOT_EQUAL_UINT32(seen[i], seen[j]);
        }
    }
}

static void test_only_one_banner_shows_at_a_time(void) {
    n().info("first");
    n().info("second");

    n().update();
    TEST_ASSERT_TRUE(n().isShowing());
    const int after_first = lv_test_live_objects();

    n().update(); /* second is queued, but the first is still up */
    TEST_ASSERT_EQUAL_INT(after_first, lv_test_live_objects());
}

static void test_a_banner_dismisses_itself_after_its_duration(void) {
    n().setDisplayDuration(4000);
    n().info("transient");
    n().update();
    TEST_ASSERT_TRUE(n().isShowing());

    test_time_advance_us(3999LL * 1000);
    n().update();
    TEST_ASSERT_TRUE(n().isShowing()); /* not yet */

    test_time_advance_us(2LL * 1000);
    n().update();
    TEST_ASSERT_FALSE(n().isShowing());
}

static void test_dismissing_a_banner_frees_it(void) {
    /* The panel runs for months. A banner per event that is never freed is a
     * heap leak with a very long fuse. */
    n().info("one");
    n().update();
    TEST_ASSERT_TRUE(lv_test_live_objects() > 0);

    test_time_advance_us(5LL * 1000 * 1000);
    n().update();
    TEST_ASSERT_EQUAL_INT(0, lv_test_live_objects());
}

static void test_a_run_of_notifications_leaves_nothing_behind(void) {
    for (int i = 0; i < NOTIFY_QUEUE - 1; i++) {
        char msg[32];
        std::snprintf(msg, sizeof(msg), "event %d", i);
        n().info(msg);
    }
    drain();
    TEST_ASSERT_EQUAL_INT(0, lv_test_live_objects());
    TEST_ASSERT_FALSE(n().isShowing());
}

static void test_the_next_notification_shows_once_the_last_is_gone(void) {
    n().info("first");
    n().info("second");

    n().update();
    const std::string first = lv_test_last_created()->text;

    test_time_advance_us(5LL * 1000 * 1000);
    n().update(); /* dismisses the first */
    n().update(); /* shows the second */

    TEST_ASSERT_TRUE(n().isShowing());
    TEST_ASSERT_EQUAL_STRING("first", first.c_str());
    TEST_ASSERT_EQUAL_STRING("second", lv_test_last_created()->text);
}

static void test_the_slide_in_animation_is_started(void) {
    /* The banner is created off-screen at y=-50 and animated down. If the
     * animation never runs it sits above the top edge and the user sees
     * nothing at all — the worst kind of failure, because everything else
     * reports success. */
    n().info("visible?");
    n().update();

    TEST_ASSERT_EQUAL_INT(1, lv_test_anim_count());
    TEST_ASSERT_TRUE(lv_test_last_created()->parent->y >= 0);
}

/* ─── Message handling ───────────────────────────────────────────────────── */

static void test_a_long_message_is_truncated_not_overflowed(void) {
    std::string long_msg(NOTIFY_MSG_LEN * 3, 'x');
    n().info(long_msg.c_str());

    NotifyEntry recent[4];
    const uint8_t got = n().getRecent(recent, 4);
    TEST_ASSERT_TRUE(got >= 1);
    TEST_ASSERT_EQUAL_INT(NOTIFY_MSG_LEN - 1, (int)std::strlen(recent[0].message));
}

static void test_an_empty_message_is_accepted(void) {
    n().info("");
    n().update();
    TEST_ASSERT_TRUE(n().isShowing());
}

static void test_a_null_message_does_not_crash(void) {
    /* show() is public and takes a const char*. A caller formatting a message
     * from a failed lookup can hand it nullptr, and strncpy(dst, nullptr, n)
     * is undefined behaviour, not an empty string. */
    n().show(NotifyType::INFO, nullptr);
    n().update();
    TEST_ASSERT_TRUE(n().isShowing());

    NotifyEntry recent[2];
    const uint8_t got = n().getRecent(recent, 2);
    TEST_ASSERT_TRUE(got >= 1);
}

static void test_a_source_mac_is_recorded_when_given(void) {
    const uint8_t mac[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    n().show(NotifyType::WARNING, "from a device", mac);

    NotifyEntry recent[2];
    TEST_ASSERT_TRUE(n().getRecent(recent, 2) >= 1);
    TEST_ASSERT_EQUAL_MEMORY(mac, recent[0].source_mac, 6);
}

static void test_no_source_mac_leaves_zeroes_not_the_previous_one(void) {
    /* Reusing a ring slot must not leave the last device's address attached to
     * an unrelated message — the dashboard shows that address to a human. */
    const uint8_t mac[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    n().show(NotifyType::WARNING, "with mac", mac);
    n().show(NotifyType::INFO, "without mac");

    NotifyEntry recent[2];
    TEST_ASSERT_EQUAL_UINT8(2, n().getRecent(recent, 2));
    const uint8_t zero[6] = {0, 0, 0, 0, 0, 0};
    TEST_ASSERT_EQUAL_STRING("without mac", recent[0].message);
    TEST_ASSERT_EQUAL_MEMORY(zero, recent[0].source_mac, 6);
}

/* ─── The web push hook ──────────────────────────────────────────────────── */

static void test_the_web_push_fires_immediately_not_on_display(void) {
    /* A browser watching the SSE stream should hear about an event when it
     * happens, not when the panel gets round to drawing it — which may be
     * half a minute later behind a full queue. */
    n().setWebPushCallback(onWebPush);
    n().error("Command failed");

    TEST_ASSERT_EQUAL_INT(1, g_push_calls);
    TEST_ASSERT_EQUAL_INT((int)NotifyType::ERROR_N, (int)g_push_type);
    TEST_ASSERT_EQUAL_STRING("Command failed", g_push_msg);

    n().setWebPushCallback(nullptr);
}

static void test_every_queued_notification_is_pushed_even_when_dropped(void) {
    /* Overflowing the display queue must not lose the event from the web
     * stream: the browser has its own history and no display constraint. */
    n().setWebPushCallback(onWebPush);
    for (int i = 0; i < NOTIFY_QUEUE * 2; i++) {
        n().info("flood");
    }
    TEST_ASSERT_EQUAL_INT(NOTIFY_QUEUE * 2, g_push_calls);
    n().setWebPushCallback(nullptr);
}

static void test_clearing_the_callback_stops_the_pushes(void) {
    n().setWebPushCallback(onWebPush);
    n().info("heard");
    n().setWebPushCallback(nullptr);
    n().info("not heard");
    TEST_ASSERT_EQUAL_INT(1, g_push_calls);
}

/* ─── History for the dashboard ──────────────────────────────────────────── */

static void test_history_returns_newest_first(void) {
    n().info("oldest");
    n().info("middle");
    n().info("newest");

    NotifyEntry recent[3];
    TEST_ASSERT_EQUAL_UINT8(3, n().getRecent(recent, 3));
    TEST_ASSERT_EQUAL_STRING("newest", recent[0].message);
    TEST_ASSERT_EQUAL_STRING("middle", recent[1].message);
    TEST_ASSERT_EQUAL_STRING("oldest", recent[2].message);
}

static void test_history_honours_the_caller_s_limit(void) {
    for (int i = 0; i < 5; i++) {
        char msg[16];
        std::snprintf(msg, sizeof(msg), "e%d", i);
        n().info(msg);
    }

    NotifyEntry recent[2];
    TEST_ASSERT_EQUAL_UINT8(2, n().getRecent(recent, 2));
    TEST_ASSERT_EQUAL_STRING("e4", recent[0].message);
    TEST_ASSERT_EQUAL_STRING("e3", recent[1].message);
}

static void test_history_keeps_more_than_the_display_queue(void) {
    /* History is deliberately twice the queue: the display drops what it
     * cannot show, the dashboard should still be able to explain what
     * happened. */
    const int total = NOTIFY_QUEUE * 2;
    for (int i = 0; i < total; i++) {
        char msg[16];
        std::snprintf(msg, sizeof(msg), "h%d", i);
        n().info(msg);
    }

    NotifyEntry recent[NOTIFY_QUEUE * 2];
    TEST_ASSERT_EQUAL_UINT8(total, n().getRecent(recent, total));
    TEST_ASSERT_EQUAL_STRING("h15", recent[0].message);
}

static void test_history_overwrites_oldest_when_it_wraps(void) {
    const int capacity = NOTIFY_QUEUE * 2;
    for (int i = 0; i < capacity + 3; i++) {
        char msg[16];
        std::snprintf(msg, sizeof(msg), "w%d", i);
        n().info(msg);
    }

    NotifyEntry recent[NOTIFY_QUEUE * 2];
    const uint8_t got = n().getRecent(recent, capacity);
    TEST_ASSERT_EQUAL_UINT8(capacity, got);
    TEST_ASSERT_EQUAL_STRING("w18", recent[0].message);
    /* The three oldest are gone, not duplicated. */
    for (uint8_t i = 0; i < got; i++) {
        TEST_ASSERT_NOT_EQUAL_INT(0, std::strcmp("w0", recent[i].message));
    }
}

static void test_history_refuses_a_null_destination(void) {
    TEST_ASSERT_EQUAL_UINT8(0, n().getRecent(nullptr, 4));
}

static void test_history_refuses_a_zero_length_destination(void) {
    NotifyEntry recent[1];
    TEST_ASSERT_EQUAL_UINT8(0, n().getRecent(recent, 0));
}

/* ─── The display queue under pressure ───────────────────────────────────── */

static void test_the_queue_drops_the_oldest_when_it_overflows(void) {
    /* A burst at boot — every device announcing at once — must not lock the
     * panel out of showing what is happening now. The newest wins. */
    for (int i = 0; i < NOTIFY_QUEUE * 2; i++) {
        char msg[16];
        std::snprintf(msg, sizeof(msg), "q%d", i);
        n().info(msg);
    }

    n().update();
    TEST_ASSERT_TRUE(n().isShowing());

    /* Whatever is shown first is one of the later ones, not "q0". */
    TEST_ASSERT_NOT_EQUAL_INT(0, std::strcmp("q0", lv_test_last_created()->text));
}

static void test_the_queue_holds_one_fewer_than_its_slot_count(void) {
    /* A ring that distinguishes empty from full by head != tail can hold
     * NOTIFY_QUEUE-1 entries, not NOTIFY_QUEUE. Written down because the
     * constant reads like a capacity and is not one. */
    for (int i = 0; i < NOTIFY_QUEUE - 1; i++) {
        char msg[16];
        std::snprintf(msg, sizeof(msg), "c%d", i);
        n().info(msg);
    }

    int shown = 0;
    for (int i = 0; i < NOTIFY_QUEUE * 2; i++) {
        n().update();
        if (n().isShowing()) {
            shown++;
            test_time_advance_us(5LL * 1000 * 1000);
            n().update(); /* dismiss */
        }
    }
    TEST_ASSERT_EQUAL_INT(NOTIFY_QUEUE - 1, shown);
}

/* ─── Duration ───────────────────────────────────────────────────────────── */

static void test_a_custom_duration_is_respected(void) {
    n().setDisplayDuration(1000);
    n().info("quick");
    n().update();
    TEST_ASSERT_TRUE(n().isShowing());

    test_time_advance_us(1100LL * 1000);
    n().update();
    TEST_ASSERT_FALSE(n().isShowing());
}

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_nothing_is_showing_before_anything_is_posted);
    RUN_TEST(test_a_notification_appears_on_the_next_update);
    RUN_TEST(test_a_banner_carries_the_message);
    RUN_TEST(test_each_severity_gets_its_own_colour);
    RUN_TEST(test_only_one_banner_shows_at_a_time);
    RUN_TEST(test_a_banner_dismisses_itself_after_its_duration);
    RUN_TEST(test_dismissing_a_banner_frees_it);
    RUN_TEST(test_a_run_of_notifications_leaves_nothing_behind);
    RUN_TEST(test_the_next_notification_shows_once_the_last_is_gone);
    RUN_TEST(test_the_slide_in_animation_is_started);

    RUN_TEST(test_a_long_message_is_truncated_not_overflowed);
    RUN_TEST(test_an_empty_message_is_accepted);
    RUN_TEST(test_a_null_message_does_not_crash);
    RUN_TEST(test_a_source_mac_is_recorded_when_given);
    RUN_TEST(test_no_source_mac_leaves_zeroes_not_the_previous_one);

    RUN_TEST(test_the_web_push_fires_immediately_not_on_display);
    RUN_TEST(test_every_queued_notification_is_pushed_even_when_dropped);
    RUN_TEST(test_clearing_the_callback_stops_the_pushes);

    RUN_TEST(test_history_returns_newest_first);
    RUN_TEST(test_history_honours_the_caller_s_limit);
    RUN_TEST(test_history_keeps_more_than_the_display_queue);
    RUN_TEST(test_history_overwrites_oldest_when_it_wraps);
    RUN_TEST(test_history_refuses_a_null_destination);
    RUN_TEST(test_history_refuses_a_zero_length_destination);

    RUN_TEST(test_the_queue_drops_the_oldest_when_it_overflows);
    RUN_TEST(test_the_queue_holds_one_fewer_than_its_slot_count);

    RUN_TEST(test_a_custom_duration_is_respected);

    return UNITY_END();
}
