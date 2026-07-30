/*
 * Frame-difference motion detection.
 *
 * Driven by synthetic frames, which is the only way to test this repeatably —
 * a real camera never produces the same two frames twice.
 */

#include "unity.h"

#include <cstring>
#include <vector>

#include "motion_detector.h"

static constexpr int W = 160;
static constexpr int H = 120;

static MotionDetector det;
static int64_t now;
static std::vector<uint8_t> frame;

void setUp(void) {
    det.reset();
    now = 1000000;
    frame.assign(static_cast<size_t>(W) * H, 100); /* flat mid-grey */
}

void tearDown(void) {}

/** Paint a filled rectangle into the frame. */
static void rect(int x0, int y0, int w, int h, uint8_t value) {
    for (int y = y0; y < y0 + h && y < H; y++) {
        for (int x = x0; x < x0 + w && x < W; x++) {
            frame[static_cast<size_t>(y) * W + x] = value;
        }
    }
}

/** Feed the current frame n times, advancing the clock a frame at a time. */
static MotionResult feedTimes(int n, int64_t step_ms = 100) {
    MotionResult r;
    for (int i = 0; i < n; i++) {
        now += step_ms * 1000;
        r = det.feed(frame.data(), W, H, now);
    }
    return r;
}

/** Get past warm-up on a static scene. */
static void warmUp() {
    feedTimes(MOTION_WARMUP_FRAMES + 2);
    TEST_ASSERT_TRUE(det.isWarmedUp());
}

/* ─── Warm-up ────────────────────────────────────────────────────────────── */

static void test_no_motion_is_reported_during_warmup(void) {
    /*
     * The real reason this exists: auto-exposure settles over the first
     * second and moves every cell at once. Without warm-up a doorbell
     * announces motion the moment it is powered on.
     */
    for (int i = 0; i < MOTION_WARMUP_FRAMES; i++) {
        /*
         * Swing the whole frame between dark and bright, well past
         * MOTION_CELL_THRESHOLD, so every cell genuinely registers as changed.
         * An earlier version of this test stepped brightness by 15 — below the
         * threshold — so no cell ever changed and it passed without exercising
         * the warm-up guard at all.
         */
        rect(0, 0, W, H, static_cast<uint8_t>(i % 2 ? 30 : 220));
        now += 100000;
        const MotionResult r = det.feed(frame.data(), W, H, now);
        TEST_ASSERT_TRUE(r.warming_up);
        TEST_ASSERT_FALSE(r.motion);
        if (i > 0) {
            /* ...and prove the change really was visible to the detector. */
            TEST_ASSERT_TRUE(r.percent > 50);
        }
    }
}

static void test_warmed_up_after_enough_frames(void) {
    TEST_ASSERT_FALSE(det.isWarmedUp());
    warmUp();
}

/* ─── Detection ──────────────────────────────────────────────────────────── */

static void test_a_static_scene_is_not_motion(void) {
    warmUp();
    const MotionResult r = feedTimes(5);
    TEST_ASSERT_FALSE(r.motion);
    TEST_ASSERT_EQUAL_UINT8(0, r.changed);
}

static void test_a_large_change_is_motion(void) {
    warmUp();
    rect(0, 0, W / 2, H, 220); /* half the frame goes bright */
    now += 100000;
    const MotionResult r = det.feed(frame.data(), W, H, now);
    TEST_ASSERT_TRUE(r.motion);
    TEST_ASSERT_TRUE(r.percent >= det.areaPercent());
}

static void test_a_tiny_change_is_not_motion(void) {
    warmUp();
    /* One grid cell's worth: a leaf, a bird, sensor noise. */
    rect(0, 0, W / MOTION_GRID_W, H / MOTION_GRID_H, 255);
    now += 100000;
    const MotionResult r = det.feed(frame.data(), W, H, now);
    TEST_ASSERT_FALSE(r.motion);
    TEST_ASSERT_TRUE(r.percent < det.areaPercent());
}

static void test_a_dim_change_below_the_cell_threshold_is_ignored(void) {
    warmUp();
    /* Whole frame, but only a few levels brighter — a cloud, not a person. */
    rect(0, 0, W, H, static_cast<uint8_t>(100 + MOTION_CELL_THRESHOLD - 5));
    now += 100000;
    const MotionResult r = det.feed(frame.data(), W, H, now);
    TEST_ASSERT_FALSE(r.motion);
    TEST_ASSERT_EQUAL_UINT8(0, r.changed);
}

/* ─── Cooldown ───────────────────────────────────────────────────────────── */

static void test_motion_is_not_reported_twice_inside_the_cooldown(void) {
    warmUp();
    rect(0, 0, W / 2, H, 220);
    now += 100000;
    TEST_ASSERT_TRUE(det.feed(frame.data(), W, H, now).motion);

    /* Keep the scene changing; it must stay quiet until the cooldown passes. */
    for (int i = 0; i < 5; i++) {
        rect(0, 0, W / 2, H, static_cast<uint8_t>(i % 2 ? 220 : 40));
        now += 200000;
        TEST_ASSERT_FALSE(det.feed(frame.data(), W, H, now).motion);
    }
}

static void test_motion_reports_again_after_the_cooldown(void) {
    warmUp();
    rect(0, 0, W / 2, H, 220);
    now += 100000;
    TEST_ASSERT_TRUE(det.feed(frame.data(), W, H, now).motion);

    now += static_cast<int64_t>(MOTION_COOLDOWN_MS + 500) * 1000;
    rect(0, 0, W / 2, H, 40);
    TEST_ASSERT_TRUE(det.feed(frame.data(), W, H, now).motion);
}

/* ─── Sensitivity ────────────────────────────────────────────────────────── */

static void test_sensitivity_can_be_tightened(void) {
    warmUp();
    det.setAreaPercent(90); /* almost the whole frame must move */
    rect(0, 0, W / 2, H, 220);
    now += 100000;
    TEST_ASSERT_FALSE(det.feed(frame.data(), W, H, now).motion);
}

static void test_area_percent_is_clamped_to_something_usable(void) {
    det.setAreaPercent(0);
    TEST_ASSERT_EQUAL_UINT8(1, det.areaPercent());
    det.setAreaPercent(200);
    TEST_ASSERT_EQUAL_UINT8(100, det.areaPercent());
}

/* ─── Robustness ─────────────────────────────────────────────────────────── */

static void test_a_null_frame_is_refused(void) {
    const MotionResult r = det.feed(nullptr, W, H, now);
    TEST_ASSERT_FALSE(r.motion);
}

static void test_a_frame_smaller_than_the_grid_is_refused(void) {
    uint8_t tiny[4]      = {0, 0, 0, 0};
    const MotionResult r = det.feed(tiny, 2, 2, now);
    TEST_ASSERT_FALSE(r.motion);
}

static void test_reset_warms_up_again(void) {
    warmUp();
    det.reset();
    TEST_ASSERT_FALSE(det.isWarmedUp());

    /* And a big change straight after a reset must not fire. */
    rect(0, 0, W, H, 250);
    now += 100000;
    TEST_ASSERT_FALSE(det.feed(frame.data(), W, H, now).motion);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_no_motion_is_reported_during_warmup);
    RUN_TEST(test_warmed_up_after_enough_frames);
    RUN_TEST(test_a_static_scene_is_not_motion);
    RUN_TEST(test_a_large_change_is_motion);
    RUN_TEST(test_a_tiny_change_is_not_motion);
    RUN_TEST(test_a_dim_change_below_the_cell_threshold_is_ignored);
    RUN_TEST(test_motion_is_not_reported_twice_inside_the_cooldown);
    RUN_TEST(test_motion_reports_again_after_the_cooldown);
    RUN_TEST(test_sensitivity_can_be_tightened);
    RUN_TEST(test_area_percent_is_clamped_to_something_usable);
    RUN_TEST(test_a_null_frame_is_refused);
    RUN_TEST(test_a_frame_smaller_than_the_grid_is_refused);
    RUN_TEST(test_reset_warms_up_again);
    return UNITY_END();
}
