/*
 * =============================================================================
 * FILE:        scheduler.h
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x)
 * =============================================================================
 * 
 * Scheduler — Time-based automation.
 * 
 * Provides:
 *   - Recurring tasks (every N seconds/minutes/hours)
 *   - Time-of-day triggers (at 22:00, at 06:30)
 *   - One-shot delayed tasks (in 5 minutes, do X)
 *   - Paired with Scene Engine actions
 *   - Runs on the controller
 * 
 * =============================================================================
 * BEGINNER'S GUIDE
 * =============================================================================
 * 
 * The Scene Engine reacts to CONDITIONS (temp > 30).
 * The Scheduler reacts to TIME.
 * 
 * Examples:
 *     Every 30 minutes  → query all sensors
 *     At 22:00          → turn off all lights
 *     At 06:30          → open garage door
 *     In 10 minutes     → turn off socket (one-shot)
 *     Every 5 seconds   → send heartbeat (internal)
 * 
 * 
 * TIME TRACKING:
 * ~~~~~~~~~~~~~~
 * ESP32 doesn't have a real-time clock (no battery-backed RTC).
 * We track time as "seconds since boot" which is good enough for:
 *   - Recurring intervals (every N seconds)
 *   - Delayed one-shots (in N minutes)
 * 
 * For time-of-day triggers, the controller needs either:
 *   - NTP sync via WiFi (best)
 *   - Manual time set via web dashboard
 *   - External RTC module (DS3231)
 * 
 * We support both modes:
 *   - INTERVAL mode: fires every N seconds (no clock needed)
 *   - TIME_OF_DAY mode: fires at HH:MM (needs clock set)
 * 
 * 
 *     ┌────────────────────────────────────────┐
 *     │  Scheduler evaluates every 1 second    │
 *     │                                        │
 *     │  Task 0: every 1800s → query sensors   │
 *     │  Task 1: at 22:00 → lights off         │
 *     │  Task 2: in 600s → socket off (once)   │
 *     │  Task 3: every 5s → heartbeat          │
 *     └────────────────────────────────────────┘
 * 
 * =============================================================================
 * USAGE
 * =============================================================================
 * 
 *     Scheduler& sched = Scheduler::instance();
 *     sched.begin();
 * 
 *     // Every 30 minutes: query sensors
 *     sched.addInterval("Poll sensors", 30 * 60, []() {
 *         auto* sensor = DeviceRegistry::instance().findByRole(DeviceRole::SENSOR);
 *         if (sensor && sensor->online)
 *             MessageProtocol::instance().sendQuery(sensor->mac, CmdId::GET_TEMPERATURE);
 *     });
 * 
 *     // At 22:00: lights off
 *     sched.addTimeOfDay("Bedtime", 22, 0, []() {
 *         RoomRegistry::instance().sendToRoom(0, CmdId::OFF);
 *     });
 * 
 *     // One-shot: turn off socket in 10 minutes
 *     sched.addOneShot("Socket timer", 600, []() {
 *         auto* sock = DeviceRegistry::instance().findByRole(DeviceRole::SOCKET);
 *         if (sock) MessageProtocol::instance().sendCommand(sock->mac, CmdId::OFF);
 *     });
 * 
 *     // In main loop:
 *     sched.tick();  // call every ~1 second
 * 
 * =============================================================================
 */

#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <cstdint>
#include <cstring>
#include <functional>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"

/* ─── Constants ──────────────────────────────────────────────────────────── */

#define MAX_TASKS   16

/* ─── Task Types ─────────────────────────────────────────────────────────── */

enum class TaskType : uint8_t {
    NONE,
    INTERVAL,       ///< Fires every N seconds
    TIME_OF_DAY,    ///< Fires at HH:MM daily
    ONE_SHOT,       ///< Fires once after N seconds, then auto-removes
};

/* ─── Task Callback ──────────────────────────────────────────────────────── */

using TaskCallback = std::function<void()>;

/* ─── Task Entry ─────────────────────────────────────────────────────────── */

struct ScheduledTask {
    bool            active;
    TaskType        type;
    char            name[20];
    TaskCallback    callback;

    /* For INTERVAL */
    uint32_t        interval_sec;
    int64_t         last_fire_us;

    /* For TIME_OF_DAY */
    uint8_t         hour;       ///< 0-23
    uint8_t         minute;     ///< 0-59
    bool            fired_today;

    /* For ONE_SHOT */
    int64_t         fire_at_us; ///< Absolute time to fire
};

/* ─── Main Class ─────────────────────────────────────────────────────────── */

class Scheduler {
public:
    static Scheduler& instance();
    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    esp_err_t begin();

    /* ─── Add Tasks ────────────────────────────────────────────────── */

    /**
     * @brief Add a recurring interval task.
     * @param name          Human-readable name
     * @param interval_sec  Seconds between firings
     * @param cb            Function to call
     * @return Task index, or -1 if full
     */
    int addInterval(const char* name, uint32_t interval_sec, TaskCallback cb);

    /**
     * @brief Add a time-of-day task (fires once daily).
     * Requires setTime() to have been called.
     * @param name   Task name
     * @param hour   0-23
     * @param minute 0-59
     * @param cb     Function to call
     * @return Task index, or -1 if full
     */
    int addTimeOfDay(const char* name, uint8_t hour, uint8_t minute,
                      TaskCallback cb);

    /**
     * @brief Add a one-shot delayed task.
     * Fires once after delay_sec, then auto-removes.
     * @param name      Task name
     * @param delay_sec Seconds from now
     * @param cb        Function to call
     * @return Task index, or -1 if full
     */
    int addOneShot(const char* name, uint32_t delay_sec, TaskCallback cb);

    /* ─── Remove ───────────────────────────────────────────────────── */

    void removeTask(int index);
    void clearAll();

    /* ─── Time Management ──────────────────────────────────────────── */

    /**
     * @brief Set current time (for TIME_OF_DAY tasks).
     * Call after NTP sync or manual set from dashboard.
     */
    void setTime(uint8_t hour, uint8_t minute, uint8_t second);

    /** @brief Get current hour (0-23), or -1 if not set */
    int getCurrentHour() const;

    /** @brief Get current minute (0-59), or -1 if not set */
    int getCurrentMinute() const;

    /** @brief Is the clock set? */
    bool isTimeSet() const;

    /* ─── Tick ─────────────────────────────────────────────────────── */

    /**
     * @brief Evaluate all tasks. Call every ~1 second from main loop.
     */
    void tick();

    /* ─── Query ────────────────────────────────────────────────────── */

    uint8_t getTaskCount() const;
    const ScheduledTask* getTask(int index) const;

private:
    Scheduler();
    ~Scheduler() = default;

    ScheduledTask _tasks[MAX_TASKS];

    /* Soft clock (seconds since setTime was called) */
    bool    _time_set;
    int64_t _time_base_us;      ///< esp_timer when setTime() was called
    uint32_t _time_base_sec;    ///< Total seconds of day at setTime()
};

#endif // SCHEDULER_H
