/*
 * =============================================================================
 * FILE:        event_logger.cpp
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * =============================================================================
 */

#include "event_logger.h"
#include <cstdarg>

static const char* TAG = "EventLog";

/* =============================================================================
 * SINGLETON
 * ========================================================================== */

EventLogger& EventLogger::instance() {
    static EventLogger inst;
    return inst;
}

EventLogger::EventLogger() : _head(0), _total_count(0) {
    memset(_ring, 0, sizeof(_ring));
}

esp_err_t EventLogger::begin() {
    ESP_LOGI(TAG, "Event Logger ready (ring buffer: %d entries)", EVENT_LOG_SIZE);
    return ESP_OK;
}

/* =============================================================================
 * STRING HELPERS
 * ========================================================================== */

const char* EventLogger::severityStr(Severity s) {
    switch (s) {
        case Severity::DEBUG:
            return "DEBUG";
        case Severity::INFO:
            return "INFO";
        case Severity::WARN:
            return "WARN";
        case Severity::ERROR:
            return "ERROR";
        case Severity::ALERT:
            return "ALERT";
        default:
            return "?";
    }
}

const char* EventLogger::categoryStr(EventCat c) {
    switch (c) {
        case EventCat::SYSTEM:
            return "SYSTEM";
        case EventCat::DEVICE:
            return "DEVICE";
        case EventCat::COMMAND:
            return "COMMAND";
        case EventCat::SENSOR:
            return "SENSOR";
        case EventCat::SCENE:
            return "SCENE";
        case EventCat::PAIRING:
            return "PAIRING";
        case EventCat::NETWORK:
            return "NETWORK";
        case EventCat::SCHEDULER:
            return "SCHEDULER";
        default:
            return "?";
    }
}

/* =============================================================================
 * CORE: ADD ENTRY
 * ========================================================================== */

void EventLogger::addEntry(Severity sev, EventCat cat, const uint8_t src[6], const char* msg) {
    EventEntry& e  = _ring[_head];
    e.valid        = true;
    e.timestamp_ms = (uint32_t)(esp_timer_get_time() / 1000);
    e.severity     = sev;
    e.category     = cat;

    if (src) {
        memcpy(e.source_mac, src, 6);
    } else {
        memset(e.source_mac, 0, 6);
    }

    strncpy(e.message, msg, EVENT_MSG_LEN - 1);
    e.message[EVENT_MSG_LEN - 1] = '\0';

    /* Also print to ESP_LOG for serial monitoring */
    const char* sev_str = severityStr(sev);
    const char* cat_str = categoryStr(cat);

    if (src && (src[0] || src[1] || src[2] || src[3] || src[4] || src[5])) {
        ESP_LOGI(TAG, "[%s][%s] ...%02X:%02X: %s", sev_str, cat_str, src[4], src[5], msg);
    } else {
        ESP_LOGI(TAG, "[%s][%s] %s", sev_str, cat_str, msg);
    }

    _head = (_head + 1) % EVENT_LOG_SIZE;
    _total_count++;
}

/* =============================================================================
 * LOGGING METHODS
 * ========================================================================== */

void EventLogger::log(Severity sev, EventCat cat, const uint8_t src[6], const char* fmt, ...) {
    char buf[EVENT_MSG_LEN];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    addEntry(sev, cat, src, buf);
}

/* Convenience wrappers using va_list forwarding */

#define DEFINE_LOG_METHOD(name, severity)                                              \
    void EventLogger::name(EventCat cat, const uint8_t src[6], const char* fmt, ...) { \
        char buf[EVENT_MSG_LEN];                                                       \
        va_list args;                                                                  \
        va_start(args, fmt);                                                           \
        vsnprintf(buf, sizeof(buf), fmt, args);                                        \
        va_end(args);                                                                  \
        addEntry(severity, cat, src, buf);                                             \
    }

DEFINE_LOG_METHOD(debug, Severity::DEBUG)
DEFINE_LOG_METHOD(info, Severity::INFO)
DEFINE_LOG_METHOD(warn, Severity::WARN)
DEFINE_LOG_METHOD(error, Severity::ERROR)
DEFINE_LOG_METHOD(alert, Severity::ALERT)

#undef DEFINE_LOG_METHOD

/* =============================================================================
 * QUERIES
 * =============================================================================
 * All queries return newest-first by walking backwards from _head.
 * ========================================================================== */

uint8_t EventLogger::getRecent(EventEntry* out, uint8_t max_count) const {
    if (!out || max_count == 0)
        return 0;

    uint8_t count = 0;
    int idx       = (_head + EVENT_LOG_SIZE - 1) % EVENT_LOG_SIZE;

    for (int i = 0; i < EVENT_LOG_SIZE && count < max_count; i++) {
        if (_ring[idx].valid) {
            out[count++] = _ring[idx];
        }
        idx = (idx + EVENT_LOG_SIZE - 1) % EVENT_LOG_SIZE;
    }
    return count;
}

uint8_t EventLogger::getByCategory(EventCat cat, EventEntry* out, uint8_t max_count) const {
    if (!out || max_count == 0)
        return 0;

    uint8_t count = 0;
    int idx       = (_head + EVENT_LOG_SIZE - 1) % EVENT_LOG_SIZE;

    for (int i = 0; i < EVENT_LOG_SIZE && count < max_count; i++) {
        if (_ring[idx].valid && _ring[idx].category == cat) {
            out[count++] = _ring[idx];
        }
        idx = (idx + EVENT_LOG_SIZE - 1) % EVENT_LOG_SIZE;
    }
    return count;
}

uint8_t EventLogger::getBySeverity(Severity min_sev, EventEntry* out, uint8_t max_count) const {
    if (!out || max_count == 0)
        return 0;

    uint8_t count = 0;
    int idx       = (_head + EVENT_LOG_SIZE - 1) % EVENT_LOG_SIZE;

    for (int i = 0; i < EVENT_LOG_SIZE && count < max_count; i++) {
        if (_ring[idx].valid && _ring[idx].severity >= min_sev) {
            out[count++] = _ring[idx];
        }
        idx = (idx + EVENT_LOG_SIZE - 1) % EVENT_LOG_SIZE;
    }
    return count;
}

uint8_t EventLogger::getByDevice(const uint8_t mac[6], EventEntry* out, uint8_t max_count) const {
    if (!out || max_count == 0 || !mac)
        return 0;

    uint8_t count = 0;
    int idx       = (_head + EVENT_LOG_SIZE - 1) % EVENT_LOG_SIZE;

    for (int i = 0; i < EVENT_LOG_SIZE && count < max_count; i++) {
        if (_ring[idx].valid && memcmp(_ring[idx].source_mac, mac, 6) == 0) {
            out[count++] = _ring[idx];
        }
        idx = (idx + EVENT_LOG_SIZE - 1) % EVENT_LOG_SIZE;
    }
    return count;
}

uint32_t EventLogger::getTotalCount() const {
    return _total_count;
}

uint8_t EventLogger::getBufferCount() const {
    uint8_t count = 0;
    for (const auto& e : _ring) {
        if (e.valid)
            count++;
    }
    return count;
}

/* =============================================================================
 * JSON EXPORT
 * ========================================================================== */

int EventLogger::toJSON(char* buf, int buf_size, uint8_t count) const {
    if (!buf || buf_size < 16)
        return 0;

    EventEntry entries[EVENT_LOG_SIZE];
    uint8_t found = getRecent(entries, count > EVENT_LOG_SIZE ? EVENT_LOG_SIZE : count);

    /*
     * snprintf returns what it *would* have written, not what it did. Adding
     * that straight into `pos` lets the running total exceed buf_size, and the
     * function then returns a length longer than the buffer — a caller doing
     * send(buf, n) would read past the end. `append` clamps instead, so `pos`
     * is always the number of bytes actually present.
     */
    int pos     = 0;
    auto append = [&](const char* fmt, auto... args) {
        if (pos >= buf_size - 1) {
            return;
        }
        const int would = snprintf(buf + pos, buf_size - pos, fmt, args...);
        if (would < 0) {
            return;
        }
        pos += (would < buf_size - pos) ? would : (buf_size - pos - 1);
    };

    append("%s", "{\"events\":[");

    for (uint8_t i = 0; i < found && pos < buf_size - 100; i++) {
        const EventEntry& e = entries[i];
        if (i > 0) {
            append("%s", ",");
        }

        append("{\"t\":%lu,\"sev\":\"%s\",\"cat\":\"%s\","
               "\"mac\":\"%02X:%02X:%02X:%02X:%02X:%02X\","
               "\"msg\":\"%s\"}",
               (unsigned long)e.timestamp_ms, severityStr(e.severity), categoryStr(e.category),
               e.source_mac[0], e.source_mac[1], e.source_mac[2], e.source_mac[3], e.source_mac[4],
               e.source_mac[5], e.message);
    }

    append("],\"total\":%lu,\"buffer\":%d}", (unsigned long)_total_count, found);

    return pos;
}

/* =============================================================================
 * CLEAR
 * ========================================================================== */

void EventLogger::clear() {
    memset(_ring, 0, sizeof(_ring));
    _head        = 0;
    _total_count = 0;
    ESP_LOGI(TAG, "Event log cleared");
}
