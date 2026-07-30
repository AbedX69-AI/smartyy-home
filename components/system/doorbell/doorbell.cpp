#include "doorbell.h"

/** @brief Is this raw level a press, given the wiring? */
static inline bool levelIsPress(int raw_level) {
#if DOORBELL_ACTIVE_LOW
    return raw_level == 0;
#else
    return raw_level != 0;
#endif
}

void Doorbell::reset() {
    _pressed       = false;
    _last_raw      = -1;
    _raw_change_us = 0;
    _last_ring_us  = 0;
    _last_press_us = 0;
    _press_count   = 0;
}

DoorbellEvent Doorbell::update(int raw_level, int64_t now_us) {
    /* First call establishes a baseline rather than inventing an edge: a unit
     * powered up with the button held must not report a ring for it. */
    if (_last_raw < 0) {
        _last_raw      = raw_level;
        _raw_change_us = now_us;
        _pressed       = levelIsPress(raw_level);
        return DoorbellEvent::NONE;
    }

    if (raw_level != _last_raw) {
        _last_raw      = raw_level;
        _raw_change_us = now_us;
        return DoorbellEvent::NONE; /* still bouncing */
    }

    /* Level has been steady — long enough to believe it? */
    if (now_us - _raw_change_us < static_cast<int64_t>(DOORBELL_DEBOUNCE_MS) * 1000) {
        return DoorbellEvent::NONE;
    }

    const bool now_pressed = levelIsPress(raw_level);
    if (now_pressed == _pressed) {
        return DoorbellEvent::NONE; /* no change to report */
    }

    _pressed = now_pressed;

    if (!now_pressed) {
        return DoorbellEvent::RELEASED;
    }

    /* A press. Is it a new session? */
    if (_last_press_us != 0 &&
        now_us - _last_press_us > static_cast<int64_t>(DOORBELL_SESSION_MS) * 1000) {
        _press_count = 0;
    }
    _last_press_us = now_us;

    if (_press_count < UINT8_MAX) {
        _press_count++;
    }

    /* Inside the cooldown it is counted but the house is not disturbed again. */
    if (_last_ring_us != 0 &&
        now_us - _last_ring_us < static_cast<int64_t>(DOORBELL_COOLDOWN_MS) * 1000) {
        return DoorbellEvent::REPEAT_PRESS;
    }

    _last_ring_us = now_us;
    return DoorbellEvent::RING;
}
