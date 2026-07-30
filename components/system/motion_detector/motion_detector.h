/*
 * =============================================================================
 * FILE:        motion_detector.h
 * COMPONENT:   motion_detector
 * DESCRIPTION: Frame-difference motion detection over a grayscale buffer.
 * =============================================================================
 *
 * Cheap motion detection for a doorbell camera: downsample each frame to a
 * small grid, compare cell brightness against the previous frame, and call it
 * motion when enough cells changed by enough.
 *
 * No ESP-IDF and no camera dependency — it takes a buffer of 8-bit luminance
 * and its dimensions. That is what makes it testable on the host, which
 * matters because every threshold here is a judgement call that needs
 * exercising against synthetic frames.
 *
 * WHAT IT IS NOT
 * --------------
 * Not object detection. It cannot tell a person from a cat from a cloud
 * moving over the sun. It is a cheap trigger for "point a human at this",
 * which for a doorbell is the right ambition.
 *
 * DESIGN NOTES
 * ------------
 * - **Grid, not pixels.** Comparing every pixel is noisy and slow. Averaging
 *   into cells suppresses sensor noise for free.
 * - **Warm-up.** The first frames after start are discarded. Auto-exposure
 *   settles over the first second and every cell changes; without this, a
 *   camera reports motion the instant it powers on.
 * - **Cooldown.** Motion is a state, not a stream of events. Once reported it
 *   will not report again until the cooldown passes.
 * =============================================================================
 */

#ifndef MOTION_DETECTOR_H
#define MOTION_DETECTOR_H

#include <cstdint>

/** Grid the frame is reduced to. 16x12 keeps the 4:3 aspect of the sensor. */
#define MOTION_GRID_W 16
#define MOTION_GRID_H 12
#define MOTION_CELLS  (MOTION_GRID_W * MOTION_GRID_H)

/** A cell counts as changed when its mean luminance moves by more than this. */
#define MOTION_CELL_THRESHOLD 24

/** Percentage of cells that must change before it is motion. */
#define MOTION_AREA_PERCENT 8

/** Frames ignored at startup while auto-exposure settles. */
#define MOTION_WARMUP_FRAMES 10

/** Do not report motion again within this many milliseconds. */
#define MOTION_COOLDOWN_MS 5000

/** Outcome of feeding one frame. */
struct MotionResult {
    bool motion     = false;  ///< Reportable motion this frame.
    uint8_t changed = 0;      ///< Cells that changed, 0..MOTION_CELLS.
    uint8_t percent = 0;      ///< Those cells as a percentage.
    bool warming_up = false;  ///< Still settling; result not meaningful.
};

class MotionDetector {
public:
    MotionDetector() = default;

    /**
     * @brief Feed one grayscale frame.
     *
     * @param gray    Luminance, one byte per pixel, row-major.
     * @param width   Frame width in pixels. Must be >= MOTION_GRID_W.
     * @param height  Frame height in pixels. Must be >= MOTION_GRID_H.
     * @param now_us  Monotonic microseconds, for the cooldown.
     *
     * @return What was seen. `motion` is false while warming up, on the very
     *         first frame (nothing to compare against), and during cooldown.
     */
    MotionResult feed(const uint8_t* gray, int width, int height, int64_t now_us);

    /** @brief Discard history and warm up again. */
    void reset();

    /** @brief Sensitivity, as the percentage of cells needed. 1..100. */
    void setAreaPercent(uint8_t percent);
    uint8_t areaPercent() const { return _area_percent; }

    /** @brief Per-cell brightness delta that counts as changed. */
    void setCellThreshold(uint8_t threshold) { _cell_threshold = threshold; }
    uint8_t cellThreshold() const { return _cell_threshold; }

    bool isWarmedUp() const { return _frames >= MOTION_WARMUP_FRAMES; }

private:
    uint8_t _prev[MOTION_CELLS] = {0};
    bool _has_prev              = false;
    uint32_t _frames            = 0;
    int64_t _last_report_us     = 0;
    uint8_t _area_percent       = MOTION_AREA_PERCENT;
    uint8_t _cell_threshold     = MOTION_CELL_THRESHOLD;
};

#endif /* MOTION_DETECTOR_H */
