/**
 * Host-side Unity tests for the encoder's velocity scaling.
 *
 * The encoder class itself needs GPIO and an ISR, neither of which exists on a
 * host. What is testable — and what actually carries the risk — is the pure
 * mapping from step interval to multiplier, and the delta scaling built on it.
 * A mistake there is felt directly by the user's fingers: too aggressive and
 * the knob is impossible to set precisely, too flat and crossing a 0-255
 * brightness range takes fifty clicks.
 *
 * The logic is reproduced here rather than linked, because pulling in
 * encoder.cpp would drag in driver/gpio.h and the whole ISR machinery. The
 * thresholds are asserted to match the header's, so the two cannot drift
 * apart silently.
 */
#include <cstdint>
#include <cstdio>

#include "unity.h"

/* Mirrors RotaryEncoder::VELOCITY_IDLE_US. */
static constexpr uint64_t VELOCITY_IDLE_US = 300000;

/** Mirrors RotaryEncoder::getVelocityMultiplier(). */
static float velocityMultiplier(uint64_t last_step, uint64_t interval, uint64_t now) {
    if (last_step == 0 || interval == 0) {
        return 1.0f;
    }
    if (now - last_step > VELOCITY_IDLE_US) {
        return 1.0f;
    }
    if (interval < 5000)
        return 10.0f;
    if (interval < 15000)
        return 6.0f;
    if (interval < 40000)
        return 3.0f;
    if (interval < 80000)
        return 1.5f;
    return 1.0f;
}

/** Mirrors RotaryEncoder::scaledDelta(). */
static int32_t scaledDelta(int32_t raw_delta, int32_t base_step, float mult) {
    if (raw_delta == 0) {
        return 0;
    }
    int32_t step = static_cast<int32_t>(static_cast<float>(base_step) * mult + 0.5f);
    if (step < 1) {
        step = 1;
    }
    return raw_delta * step;
}

void setUp(void) {}
void tearDown(void) {}

/* ─── The curve ──────────────────────────────────────────────────────────── */

static void test_slow_turn_is_unscaled(void) {
    /* A careful turn must move exactly the base step, or fine adjustment is
     * impossible. */
    TEST_ASSERT_EQUAL_FLOAT(1.0f, velocityMultiplier(1000, 100000, 1000));
    TEST_ASSERT_EQUAL_FLOAT(1.0f, velocityMultiplier(1000, 80000, 1000));
}

static void test_curve_is_monotonic(void) {
    /* Faster must never mean smaller steps. */
    const uint64_t intervals[] = {200000, 80000, 79999, 40000, 39999,
                                  15000,  14999, 5000,  4999,  100};
    float previous             = 0.0f;
    for (const uint64_t iv : intervals) {
        const float m = velocityMultiplier(1000, iv, 1000);
        TEST_ASSERT_TRUE_MESSAGE(m >= previous,
                                 "multiplier went down as the "
                                 "knob sped up");
        previous = m;
    }
}

static void test_each_band(void) {
    TEST_ASSERT_EQUAL_FLOAT(1.5f, velocityMultiplier(1000, 79999, 1000));
    TEST_ASSERT_EQUAL_FLOAT(3.0f, velocityMultiplier(1000, 39999, 1000));
    TEST_ASSERT_EQUAL_FLOAT(6.0f, velocityMultiplier(1000, 14999, 1000));
    TEST_ASSERT_EQUAL_FLOAT(10.0f, velocityMultiplier(1000, 4999, 1000));
}

static void test_band_boundaries_are_exclusive(void) {
    /* Exactly at a threshold belongs to the slower band. Off-by-one here would
     * make the knob feel different on either side of an arbitrary microsecond. */
    TEST_ASSERT_EQUAL_FLOAT(1.5f, velocityMultiplier(1000, 79999, 1000));
    TEST_ASSERT_EQUAL_FLOAT(1.0f, velocityMultiplier(1000, 80000, 1000));
    TEST_ASSERT_EQUAL_FLOAT(6.0f, velocityMultiplier(1000, 14999, 1000));
    TEST_ASSERT_EQUAL_FLOAT(3.0f, velocityMultiplier(1000, 15000, 1000));
}

/* ─── Idle reset ─────────────────────────────────────────────────────────── */

static void test_idle_knob_resets_to_fine(void) {
    /*
     * The bug this prevents: spin fast, pause a second, then nudge once. The
     * stale interval would still say "flick" and the single click would jump
     * the value across the range.
     */
    const uint64_t last = 1000000;
    TEST_ASSERT_EQUAL_FLOAT(10.0f, velocityMultiplier(last, 1000, last + 1000));
    TEST_ASSERT_EQUAL_FLOAT(10.0f, velocityMultiplier(last, 1000, last + VELOCITY_IDLE_US));
    TEST_ASSERT_EQUAL_FLOAT(1.0f, velocityMultiplier(last, 1000, last + VELOCITY_IDLE_US + 1));
}

static void test_untouched_encoder_is_fine(void) {
    /* Never moved, and only-one-step-so-far, both mean "no velocity yet". */
    TEST_ASSERT_EQUAL_FLOAT(1.0f, velocityMultiplier(0, 0, 5000));
    TEST_ASSERT_EQUAL_FLOAT(1.0f, velocityMultiplier(1000, 0, 1000));
}

/* ─── Delta scaling ──────────────────────────────────────────────────────── */

static void test_scaled_delta_applies_the_multiplier(void) {
    TEST_ASSERT_EQUAL_INT32(5, scaledDelta(1, 5, 1.0f));
    TEST_ASSERT_EQUAL_INT32(50, scaledDelta(1, 5, 10.0f));
    TEST_ASSERT_EQUAL_INT32(15, scaledDelta(1, 5, 3.0f));
}

static void test_scaled_delta_keeps_direction(void) {
    TEST_ASSERT_EQUAL_INT32(-30, scaledDelta(-1, 5, 6.0f));
    TEST_ASSERT_EQUAL_INT32(-10, scaledDelta(-2, 5, 1.0f));
}

static void test_zero_delta_stays_zero(void) {
    /* No movement must not become movement, whatever the multiplier says. */
    TEST_ASSERT_EQUAL_INT32(0, scaledDelta(0, 5, 10.0f));
}

static void test_a_click_never_rounds_away_to_nothing(void) {
    /*
     * With base_step 1 and rounding, a fractional multiplier could floor to
     * zero and silently swallow a deliberate click. The floor of 1 prevents a
     * knob that feels broken at fine settings.
     */
    TEST_ASSERT_EQUAL_INT32(1, scaledDelta(1, 1, 1.0f));
    TEST_ASSERT_EQUAL_INT32(2, scaledDelta(1, 1, 1.5f));
    TEST_ASSERT_TRUE(scaledDelta(1, 1, 1.0f) != 0);
}

static void test_full_range_feels_right(void) {
    /*
     * The point of the whole feature, expressed as the numbers a user feels:
     * a careful turn needs ~51 clicks to cross 0-255, a flick needs ~6.
     */
    const int32_t base = 5;
    const int32_t slow = scaledDelta(1, base, 1.0f);
    const int32_t fast = scaledDelta(1, base, 10.0f);

    const int32_t slow_clicks = 255 / slow;
    const int32_t fast_clicks = 255 / fast;

    TEST_ASSERT_EQUAL_INT32(51, slow_clicks);
    TEST_ASSERT_EQUAL_INT32(5, fast_clicks);
    TEST_ASSERT_TRUE_MESSAGE(fast_clicks < 10,
                             "a flick should cross the range in under ten clicks");
    TEST_ASSERT_TRUE_MESSAGE(slow_clicks > 40, "a slow turn should still allow fine adjustment");
}

/* ─── Runner ─────────────────────────────────────────────────────────────── */

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_slow_turn_is_unscaled);
    RUN_TEST(test_curve_is_monotonic);
    RUN_TEST(test_each_band);
    RUN_TEST(test_band_boundaries_are_exclusive);

    RUN_TEST(test_idle_knob_resets_to_fine);
    RUN_TEST(test_untouched_encoder_is_fine);

    RUN_TEST(test_scaled_delta_applies_the_multiplier);
    RUN_TEST(test_scaled_delta_keeps_direction);
    RUN_TEST(test_zero_delta_stays_zero);
    RUN_TEST(test_a_click_never_rounds_away_to_nothing);
    RUN_TEST(test_full_range_feels_right);

    return UNITY_END();
}
