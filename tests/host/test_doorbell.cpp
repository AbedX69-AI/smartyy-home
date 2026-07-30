/*
 * Doorbell button logic: debounce, cooldown, press counting, sessions.
 *
 * All of it driven by a fake clock, because every rule in this component is
 * about time and none of it can be exercised by pressing a real button in a
 * repeatable way.
 */

#include "unity.h"

#include "doorbell.h"

/* Active-low wiring: 0 = pressed, 1 = released. */
static constexpr int DOWN = 0;
static constexpr int UP   = 1;

static int64_t ms(int64_t v) {
    return v * 1000;
}

static Doorbell bell;
static int64_t now;

void setUp(void) {
    bell.reset();
    now = ms(1000); /* start away from zero so "never rung" is unambiguous */
    bell.update(UP, now);
    now += ms(DOORBELL_DEBOUNCE_MS + 1);
    bell.update(UP, now);
}

void tearDown(void) {}

/** Hold a level for a while, returning the last event seen. */
static DoorbellEvent hold(int level, int64_t duration_ms, int64_t step_ms = 10) {
    DoorbellEvent last = DoorbellEvent::NONE;
    for (int64_t t = 0; t < duration_ms; t += step_ms) {
        now += ms(step_ms);
        const DoorbellEvent e = bell.update(level, now);
        if (e != DoorbellEvent::NONE) {
            last = e;
        }
    }
    return last;
}

/* ─── Debounce ───────────────────────────────────────────────────────────── */

static void test_a_clean_press_rings(void) {
    TEST_ASSERT_EQUAL_INT((int)DoorbellEvent::RING, (int)hold(DOWN, DOORBELL_DEBOUNCE_MS + 20));
    TEST_ASSERT_TRUE(bell.isPressed());
    TEST_ASSERT_EQUAL_UINT8(1, bell.pressCount());
}

static void test_a_bounce_shorter_than_the_debounce_is_ignored(void) {
    /* Chatter: down, up, down, up, all inside the debounce window. */
    for (int i = 0; i < 4; i++) {
        now += ms(5);
        TEST_ASSERT_EQUAL_INT((int)DoorbellEvent::NONE, (int)bell.update(DOWN, now));
        now += ms(5);
        TEST_ASSERT_EQUAL_INT((int)DoorbellEvent::NONE, (int)bell.update(UP, now));
    }
    TEST_ASSERT_FALSE(bell.isPressed());
    TEST_ASSERT_EQUAL_UINT8(0, bell.pressCount());
}

static void test_release_is_reported(void) {
    hold(DOWN, DOORBELL_DEBOUNCE_MS + 20);
    TEST_ASSERT_EQUAL_INT((int)DoorbellEvent::RELEASED, (int)hold(UP, DOORBELL_DEBOUNCE_MS + 20));
    TEST_ASSERT_FALSE(bell.isPressed());
}

static void test_a_button_held_at_power_on_does_not_ring(void) {
    /*
     * A unit that boots with the button stuck down, or held by a child, must
     * not announce a ring for it. The first update establishes a baseline
     * rather than an edge.
     */
    Doorbell fresh;
    int64_t t = ms(500);
    TEST_ASSERT_EQUAL_INT((int)DoorbellEvent::NONE, (int)fresh.update(DOWN, t));
    for (int i = 0; i < 20; i++) {
        t += ms(10);
        TEST_ASSERT_EQUAL_INT((int)DoorbellEvent::NONE, (int)fresh.update(DOWN, t));
    }
    TEST_ASSERT_EQUAL_UINT8(0, fresh.pressCount());
}

/* ─── Cooldown ───────────────────────────────────────────────────────────── */

static void test_an_impatient_visitor_rings_the_house_once(void) {
    TEST_ASSERT_EQUAL_INT((int)DoorbellEvent::RING, (int)hold(DOWN, DOORBELL_DEBOUNCE_MS + 20));
    hold(UP, DOORBELL_DEBOUNCE_MS + 20);

    /* Five more jabs inside the cooldown. */
    for (int i = 0; i < 5; i++) {
        TEST_ASSERT_EQUAL_INT((int)DoorbellEvent::REPEAT_PRESS,
                              (int)hold(DOWN, DOORBELL_DEBOUNCE_MS + 20));
        hold(UP, DOORBELL_DEBOUNCE_MS + 20);
    }

    /* Counted, so the controller can say "rang 6 times"... */
    TEST_ASSERT_EQUAL_UINT8(6, bell.pressCount());
}

static void test_a_press_after_the_cooldown_rings_again(void) {
    hold(DOWN, DOORBELL_DEBOUNCE_MS + 20);
    hold(UP, DOORBELL_DEBOUNCE_MS + 20);

    now += ms(DOORBELL_COOLDOWN_MS + 100);
    TEST_ASSERT_EQUAL_INT((int)DoorbellEvent::RING, (int)hold(DOWN, DOORBELL_DEBOUNCE_MS + 20));
}

/* ─── Sessions ───────────────────────────────────────────────────────────── */

static void test_the_count_restarts_after_a_quiet_period(void) {
    hold(DOWN, DOORBELL_DEBOUNCE_MS + 20);
    hold(UP, DOORBELL_DEBOUNCE_MS + 20);
    TEST_ASSERT_EQUAL_UINT8(1, bell.pressCount());

    /* Nobody at the door for a while — the next caller is a new visitor. */
    now += ms(DOORBELL_SESSION_MS + 500);
    hold(DOWN, DOORBELL_DEBOUNCE_MS + 20);
    TEST_ASSERT_EQUAL_UINT8(1, bell.pressCount());
}

static void test_presses_within_a_session_accumulate(void) {
    for (int i = 0; i < 3; i++) {
        hold(DOWN, DOORBELL_DEBOUNCE_MS + 20);
        hold(UP, DOORBELL_DEBOUNCE_MS + 20);
        now += ms(500); /* well inside the session window */
    }
    TEST_ASSERT_EQUAL_UINT8(3, bell.pressCount());
}

/* ─── Housekeeping ───────────────────────────────────────────────────────── */

static void test_since_last_ring_is_negative_before_any_ring(void) {
    Doorbell fresh;
    TEST_ASSERT_TRUE(fresh.sinceLastRing(ms(5000)) < 0);
}

static void test_since_last_ring_measures_from_the_ring(void) {
    hold(DOWN, DOORBELL_DEBOUNCE_MS + 20);
    const int64_t at_ring = now;
    now += ms(2000);
    TEST_ASSERT_INT64_WITHIN(ms(50), ms(2000),
                             bell.sinceLastRing(now) - (now - at_ring) + ms(2000));
    TEST_ASSERT_TRUE(bell.sinceLastRing(now) > 0);
}

static void test_reset_clears_everything(void) {
    hold(DOWN, DOORBELL_DEBOUNCE_MS + 20);
    TEST_ASSERT_EQUAL_UINT8(1, bell.pressCount());
    bell.reset();
    TEST_ASSERT_EQUAL_UINT8(0, bell.pressCount());
    TEST_ASSERT_FALSE(bell.isPressed());
    TEST_ASSERT_TRUE(bell.sinceLastRing(now) < 0);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_a_clean_press_rings);
    RUN_TEST(test_a_bounce_shorter_than_the_debounce_is_ignored);
    RUN_TEST(test_release_is_reported);
    RUN_TEST(test_a_button_held_at_power_on_does_not_ring);
    RUN_TEST(test_an_impatient_visitor_rings_the_house_once);
    RUN_TEST(test_a_press_after_the_cooldown_rings_again);
    RUN_TEST(test_the_count_restarts_after_a_quiet_period);
    RUN_TEST(test_presses_within_a_session_accumulate);
    RUN_TEST(test_since_last_ring_is_negative_before_any_ring);
    RUN_TEST(test_since_last_ring_measures_from_the_ring);
    RUN_TEST(test_reset_clears_everything);
    return UNITY_END();
}
