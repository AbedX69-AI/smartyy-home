/*
 * =============================================================================
 * FILE:        doorbell.h
 * COMPONENT:   doorbell
 * DESCRIPTION: Doorbell button logic — debounce, cooldown, press counting.
 * =============================================================================
 *
 * Deliberately free of ESP-IDF: it is fed a level and a timestamp and returns
 * what happened. That keeps the part with actual rules — how long a bounce
 * lasts, how soon someone may ring again, when a session ends — testable on
 * the host, which is where every bug in this file has been found.
 *
 * The device firmware supplies gpio_get_level() and esp_timer_get_time(); the
 * tests supply a fake clock and a script of levels.
 *
 * WHY A COOLDOWN
 * --------------
 * A visitor who jabs the button six times should ring the house once, not six
 * times. The presses are still counted and reported, so the controller can
 * show "rang 6 times" — impatience is information, but it is not six events.
 * =============================================================================
 */

#ifndef DOORBELL_H
#define DOORBELL_H

#include <cstdint>

/** Button is wired active-LOW to ground with a pull-up, the usual arrangement. */
#define DOORBELL_ACTIVE_LOW 1

/** Contact bounce settles well inside this. */
#define DOORBELL_DEBOUNCE_MS 50

/** Minimum gap between two rings that both reach the house. */
#define DOORBELL_COOLDOWN_MS 3000

/** No press for this long ends the session, so the count starts again. */
#define DOORBELL_SESSION_MS 10000

/** What update() decided happened. */
enum class DoorbellEvent : uint8_t {
    NONE = 0,      ///< Nothing to report.
    RING,          ///< A real press that should reach the house.
    REPEAT_PRESS,  ///< A press inside the cooldown: counted, not announced.
    RELEASED,      ///< Button let go.
};

/**
 * @brief Debounced doorbell button with a cooldown and a press count.
 *
 * Not a singleton: a unit could have more than one button (front and back),
 * and the tests need independent instances.
 */
class Doorbell {
public:
    Doorbell() = default;

    /**
     * @brief Feed the current pin level and time.
     *
     * @param raw_level  What the GPIO reads: 0 or 1, before any interpretation.
     * @param now_us     Monotonic microseconds. Must not go backwards.
     * @return What happened, if anything.
     */
    DoorbellEvent update(int raw_level, int64_t now_us);

    /** @brief True while the button is held (after debounce). */
    bool isPressed() const { return _pressed; }

    /** @brief Presses in the current session, including ones inside cooldown. */
    uint8_t pressCount() const { return _press_count; }

    /** @brief Microseconds since the last announced ring, or -1 if never. */
    int64_t sinceLastRing(int64_t now_us) const {
        return _last_ring_us == 0 ? -1 : now_us - _last_ring_us;
    }

    /** @brief Forget everything. Used when a call is answered or hung up. */
    void reset();

private:
    bool _pressed          = false;  ///< Debounced state.
    int _last_raw          = -1;     ///< Last raw level seen, -1 = none yet.
    int64_t _raw_change_us = 0;      ///< When the raw level last changed.
    int64_t _last_ring_us  = 0;      ///< Last announced ring.
    int64_t _last_press_us = 0;      ///< Last press of any kind (session timer).
    uint8_t _press_count   = 0;
};

#endif /* DOORBELL_H */
