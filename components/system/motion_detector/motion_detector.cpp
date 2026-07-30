#include "motion_detector.h"

#include <cstdlib>

void MotionDetector::reset() {
    _has_prev       = false;
    _frames         = 0;
    _last_report_us = 0;
}

void MotionDetector::setAreaPercent(uint8_t percent) {
    if (percent < 1) {
        percent = 1;
    }
    if (percent > 100) {
        percent = 100;
    }
    _area_percent = percent;
}

MotionResult MotionDetector::feed(const uint8_t* gray, int width, int height, int64_t now_us) {
    MotionResult out;

    if (gray == nullptr || width < MOTION_GRID_W || height < MOTION_GRID_H) {
        return out;
    }

    /* Reduce to the grid by averaging each cell. Integer maths throughout:
     * this runs per frame on a device with no FPU to spare. */
    uint8_t cells[MOTION_CELLS];
    const int cell_w = width / MOTION_GRID_W;
    const int cell_h = height / MOTION_GRID_H;

    for (int gy = 0; gy < MOTION_GRID_H; gy++) {
        for (int gx = 0; gx < MOTION_GRID_W; gx++) {
            uint32_t sum = 0;
            for (int y = 0; y < cell_h; y++) {
                const uint8_t* row =
                        gray + static_cast<size_t>(gy * cell_h + y) * width + gx * cell_w;
                for (int x = 0; x < cell_w; x++) {
                    sum += row[x];
                }
            }
            const uint32_t pixels          = static_cast<uint32_t>(cell_w) * cell_h;
            cells[gy * MOTION_GRID_W + gx] = static_cast<uint8_t>(sum / (pixels ? pixels : 1));
        }
    }

    _frames++;
    out.warming_up = _frames <= MOTION_WARMUP_FRAMES;

    if (!_has_prev) {
        for (int i = 0; i < MOTION_CELLS; i++) {
            _prev[i] = cells[i];
        }
        _has_prev = true;
        return out;
    }

    uint16_t changed = 0;
    for (int i = 0; i < MOTION_CELLS; i++) {
        const int delta = static_cast<int>(cells[i]) - static_cast<int>(_prev[i]);
        if (abs(delta) > _cell_threshold) {
            changed++;
        }
        _prev[i] = cells[i];
    }

    out.changed = static_cast<uint8_t>(changed > 255 ? 255 : changed);
    out.percent = static_cast<uint8_t>((changed * 100u) / MOTION_CELLS);

    /*
     * Auto-exposure moves every cell at once during warm-up. Reporting that
     * would mean a doorbell announces motion the moment it is powered on.
     */
    if (out.warming_up) {
        return out;
    }

    if (out.percent < _area_percent) {
        return out;
    }

    /* Motion is a state, not a stream: hold off until the cooldown passes. */
    if (_last_report_us != 0 &&
        now_us - _last_report_us < static_cast<int64_t>(MOTION_COOLDOWN_MS) * 1000) {
        return out;
    }

    _last_report_us = now_us;
    out.motion      = true;
    return out;
}
