/*
 * =============================================================================
 * FILE:        event_logger.h
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x)
 * =============================================================================
 * 
 * Event Logger — System-wide event history.
 * 
 * Stores the last N events in a ring buffer (RAM).
 * Every significant thing that happens gets logged here:
 *   - Device joined / left the network
 *   - Commands sent / received
 *   - Sensor threshold alerts
 *   - Scene rules triggered
 *   - Pairing events
 *   - Errors and warnings
 * 
 * =============================================================================
 * BEGINNER'S GUIDE
 * =============================================================================
 * 
 * WHAT IS A RING BUFFER?
 * ~~~~~~~~~~~~~~~~~~~~~~
 * A fixed-size array that overwrites oldest entries when full.
 * Like a security camera that records over old footage.
 * 
 *     Index:  0    1    2    3    4    5    6    7
 *           ┌────┬────┬────┬────┬────┬────┬────┬────┐
 *           │ E8 │ E9 │ E10│ E11│ E12│ E13│ E14│ E15│
 *           └────┴────┴────┴────┴────┴────┴────┴────┘
 *             ↑ oldest                    newest ↑
 *             write pointer wraps around
 * 
 * We keep 64 events. Oldest get overwritten. No heap allocation.
 * 
 * 
 * EVENT STRUCTURE:
 * ~~~~~~~~~~~~~~~~
 *     ┌──────────────────────────────────────┐
 *     │ timestamp_ms:  12345678              │  ← millis since boot
 *     │ severity:      INFO                  │
 *     │ category:      DEVICE                │
 *     │ source_mac:    AA:BB:CC:DD:EE:FF     │  ← which device
 *     │ message:       "Kitchen Light joined" │
 *     └──────────────────────────────────────┘
 * 
 * 
 * SEVERITY LEVELS:
 *     DEBUG  — noisy, for development
 *     INFO   — normal operations (device joined, command sent)
 *     WARN   — something unusual (device offline, retry)
 *     ERROR  — something failed (command rejected, timeout)
 *     ALERT  — needs attention (sensor threshold, safety stop)
 * 
 * CATEGORIES:
 *     SYSTEM   — boot, config, scheduler
 *     DEVICE   — join, leave, state changes
 *     COMMAND  — commands sent/received/acked
 *     SENSOR   — readings, thresholds
 *     SCENE    — automation rules triggered
 *     PAIRING  — pair request/accept/reject
 *     NETWORK  — transport issues, retries
 * 
 * =============================================================================
 * USAGE
 * =============================================================================
 * 
 *     EventLogger& log = EventLogger::instance();
 *     log.begin();
 * 
 *     // Log events
 *     log.info(EventCat::DEVICE, light_mac, "Kitchen Light joined");
 *     log.warn(EventCat::SENSOR, sensor_mac, "Temp exceeded 30°C");
 *     log.error(EventCat::COMMAND, light_mac, "Command TOGGLE failed");
 *     log.alert(EventCat::SCENE, nullptr, "Rule 'Bedtime' triggered");
 * 
 *     // Query
 *     log.getRecent(out, 10);                          // last 10 events
 *     log.getByCategory(EventCat::DEVICE, out, 10);    // device events only
 *     log.getBySeverity(Severity::WARN, out, 10);      // warnings and above
 * 
 *     // For web dashboard
 *     log.toJSON(buf, sizeof(buf), 20);   // last 20 events as JSON
 * 
 * =============================================================================
 */

#ifndef EVENT_LOGGER_H
#define EVENT_LOGGER_H

#include <cstdint>
#include <cstdio>
#include <cstring>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"

/* ─── Constants ──────────────────────────────────────────────────────────── */

#define EVENT_LOG_SIZE      64      ///< Ring buffer size
#define EVENT_MSG_LEN       48      ///< Max message length

/* ─── Severity ───────────────────────────────────────────────────────────── */

enum class Severity : uint8_t {
    DEBUG = 0,
    INFO  = 1,
    WARN  = 2,
    ERROR = 3,
    ALERT = 4,
};

/* ─── Category ───────────────────────────────────────────────────────────── */

enum class EventCat : uint8_t {
    SYSTEM,
    DEVICE,
    COMMAND,
    SENSOR,
    SCENE,
    PAIRING,
    NETWORK,
    SCHEDULER,
};

/* ─── Event Entry ────────────────────────────────────────────────────────── */

struct EventEntry {
    bool        valid;
    uint32_t    timestamp_ms;   ///< Milliseconds since boot
    Severity    severity;
    EventCat    category;
    uint8_t     source_mac[6];  ///< Device MAC (or zeroed if system-level)
    char        message[EVENT_MSG_LEN];
};

/* ─── Main Class ─────────────────────────────────────────────────────────── */

class EventLogger {
public:
    static EventLogger& instance();
    EventLogger(const EventLogger&) = delete;
    EventLogger& operator=(const EventLogger&) = delete;

    esp_err_t begin();

    /* ─── Logging ──────────────────────────────────────────────────── */

    void log(Severity sev, EventCat cat, const uint8_t src_mac[6],
             const char* fmt, ...) __attribute__((format(printf, 5, 6)));

    /** Convenience methods */
    void debug(EventCat cat, const uint8_t src[6], const char* fmt, ...);
    void info(EventCat cat, const uint8_t src[6], const char* fmt, ...);
    void warn(EventCat cat, const uint8_t src[6], const char* fmt, ...);
    void error(EventCat cat, const uint8_t src[6], const char* fmt, ...);
    void alert(EventCat cat, const uint8_t src[6], const char* fmt, ...);

    /* ─── Query ────────────────────────────────────────────────────── */

    /**
     * @brief Get most recent events (newest first).
     * @param out       Output array
     * @param max_count Max entries to return
     * @return Number of entries written
     */
    uint8_t getRecent(EventEntry* out, uint8_t max_count) const;

    /** @brief Get events filtered by category */
    uint8_t getByCategory(EventCat cat, EventEntry* out, uint8_t max_count) const;

    /** @brief Get events at or above severity level */
    uint8_t getBySeverity(Severity min_sev, EventEntry* out, uint8_t max_count) const;

    /** @brief Get events from a specific device */
    uint8_t getByDevice(const uint8_t mac[6], EventEntry* out, uint8_t max_count) const;

    /** @brief Total events logged (including overwritten) */
    uint32_t getTotalCount() const;

    /** @brief Get count of entries currently in buffer */
    uint8_t getBufferCount() const;

    /* ─── JSON Export (for web dashboard) ──────────────────────────── */

    /**
     * @brief Export recent events as JSON array.
     * @param buf       Output buffer
     * @param buf_size  Buffer size
     * @param count     Number of recent events to include
     * @return Bytes written
     */
    int toJSON(char* buf, int buf_size, uint8_t count) const;

    /* ─── Clear ────────────────────────────────────────────────────── */
    void clear();

    /* ─── String helpers ───────────────────────────────────────────── */
    static const char* severityStr(Severity s);
    static const char* categoryStr(EventCat c);

private:
    EventLogger();
    ~EventLogger() = default;

    void addEntry(Severity sev, EventCat cat, const uint8_t src[6],
                   const char* msg);

    EventEntry  _ring[EVENT_LOG_SIZE];
    uint8_t     _head;          ///< Next write position
    uint32_t    _total_count;   ///< Total logged (wraps are counted)
};

#endif // EVENT_LOGGER_H
