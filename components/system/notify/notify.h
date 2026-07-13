/*
 * =============================================================================
 * FILE:        notify.h
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * LICENSE:     MIT
 * =============================================================================
 * 
 * Notification System — Toast popups + web push.
 * 
 * Shows brief notification banners on:
 *   1. The LVGL touch display (slide-in banner, auto-dismiss)
 *   2. The web dashboard (SSE push to browser)
 * 
 * =============================================================================
 * 
 *     ┌──────────────────────────────────┐
 *     │ ┌────────────────────────────┐   │
 *     │ │ ● Garage Door opened       │ ← banner slides in from top
 *     │ │   2 seconds ago            │   auto-dismisses after 4s
 *     │ └────────────────────────────┘   │
 *     │                                  │
 *     │    Normal screen content         │
 *     │                                  │
 *     └──────────────────────────────────┘
 * 
 * NOTIFICATION TYPES:
 *     INFO    — blue   — device joined, command executed
 *     SUCCESS — green  — pairing complete, scene triggered
 *     WARNING — yellow — device offline, sensor threshold
 *     ERROR   — red    — command failed, timeout
 * 
 * =============================================================================
 * USAGE
 * =============================================================================
 * 
 *     Notify& n = Notify::instance();
 *     n.begin();
 * 
 *     // Show on display
 *     n.info("Kitchen Light joined");
 *     n.success("Pairing complete!");
 *     n.warning("Sensor offline");
 *     n.error("Command failed");
 * 
 *     // Show with device context
 *     n.show(NotifyType::INFO, "Temp: 32°C", sensor_mac);
 * 
 *     // In main loop — drives animation + auto-dismiss
 *     n.update();
 * 
 * =============================================================================
 */

#ifndef NOTIFY_H
#define NOTIFY_H

#include <cstdint>
#include <cstring>
#include "esp_err.h"
#include "esp_timer.h"
#include "lvgl.h"

/* ─── Notification Type ──────────────────────────────────────────────────── */

enum class NotifyType : uint8_t {
    INFO,
    SUCCESS,
    WARNING,
    ERROR_N,    /* ERROR conflicts with ESP-IDF macro */
};

/* ─── Notification Queue Entry ───────────────────────────────────────────── */

#define NOTIFY_MSG_LEN  48
#define NOTIFY_QUEUE    8

struct NotifyEntry {
    bool        pending;
    NotifyType  type;
    char        message[NOTIFY_MSG_LEN];
    uint8_t     source_mac[6];
    int64_t     created_us;
};

/* ─── Web push callback (for SSE) ────────────────────────────────────────── */

using NotifyWebPushCb = void(*)(NotifyType type, const char* msg);

/* ─── Main Class ─────────────────────────────────────────────────────────── */

class Notify {
public:
    static Notify& instance();
    Notify(const Notify&) = delete;
    Notify& operator=(const Notify&) = delete;

    esp_err_t begin();

    /* ─── Show Notifications ───────────────────────────────────────── */

    void show(NotifyType type, const char* message,
              const uint8_t src_mac[6] = nullptr);

    void info(const char* msg, const uint8_t src[6] = nullptr);
    void success(const char* msg, const uint8_t src[6] = nullptr);
    void warning(const char* msg, const uint8_t src[6] = nullptr);
    void error(const char* msg, const uint8_t src[6] = nullptr);

    /* ─── Update (call from main loop) ─────────────────────────────── */

    /** @brief Process queue, animate banners, auto-dismiss. Call every 100ms. */
    void update();

    /* ─── Configuration ────────────────────────────────────────────── */

    /** @brief Set display time in milliseconds (default: 4000) */
    void setDisplayDuration(uint32_t ms);

    /** @brief Set web push callback for SSE */
    void setWebPushCallback(NotifyWebPushCb cb);

    /* ─── Query ────────────────────────────────────────────────────── */

    /** @brief Is a banner currently visible? */
    bool isShowing() const;

    /** @brief Get recent notifications for web API */
    uint8_t getRecent(NotifyEntry* out, uint8_t max_count) const;

private:
    Notify();
    ~Notify() = default;

    void showBanner(const NotifyEntry& entry);
    void dismissBanner();
    lv_color_t typeColor(NotifyType type);
    const char* typeIcon(NotifyType type);

    /* Queue */
    NotifyEntry     _queue[NOTIFY_QUEUE];
    uint8_t         _head;
    uint8_t         _tail;

    /* Display state */
    bool            _showing;
    int64_t         _show_start_us;
    uint32_t        _duration_ms;
    lv_obj_t*       _banner;

    /* History (ring buffer for web API) */
    NotifyEntry     _history[NOTIFY_QUEUE * 2];
    uint8_t         _hist_head;
    uint32_t        _hist_count;

    NotifyWebPushCb _web_push_cb;
};

#endif // NOTIFY_H
