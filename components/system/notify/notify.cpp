/*
 * =============================================================================
 * FILE:        notify.cpp
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * =============================================================================
 */

#include "notify.h"
#include "esp_log.h"

static const char* TAG = "Notify";

/* =============================================================================
 * SINGLETON
 * ========================================================================== */

Notify& Notify::instance() {
    static Notify inst;
    return inst;
}

Notify::Notify()
    : _head(0),
      _tail(0),
      _showing(false),
      _show_start_us(0),
      _duration_ms(4000),
      _banner(nullptr),
      _hist_head(0),
      _hist_count(0),
      _web_push_cb(nullptr) {
    memset(_queue, 0, sizeof(_queue));
    memset(_history, 0, sizeof(_history));
}

esp_err_t Notify::begin() {
    ESP_LOGI(TAG, "Notification system ready (duration: %lums)", (unsigned long)_duration_ms);
    return ESP_OK;
}

/* =============================================================================
 * CONFIG
 * ========================================================================== */

void Notify::setDisplayDuration(uint32_t ms) {
    _duration_ms = ms;
}
void Notify::setWebPushCallback(NotifyWebPushCb cb) {
    _web_push_cb = cb;
}
bool Notify::isShowing() const {
    return _showing;
}

/* =============================================================================
 * COLORS + ICONS
 * ========================================================================== */

lv_color_t Notify::typeColor(NotifyType type) {
    switch (type) {
        case NotifyType::INFO:
            return lv_color_hex(0x3498db);
        case NotifyType::SUCCESS:
            return lv_color_hex(0x00cc66);
        case NotifyType::WARNING:
            return lv_color_hex(0xf39c12);
        case NotifyType::ERROR_N:
            return lv_color_hex(0xe74c3c);
        default:
            return lv_color_hex(0x888888);
    }
}

const char* Notify::typeIcon(NotifyType type) {
    switch (type) {
        case NotifyType::INFO:
            return LV_SYMBOL_BELL;
        case NotifyType::SUCCESS:
            return LV_SYMBOL_OK;
        case NotifyType::WARNING:
            return LV_SYMBOL_WARNING;
        case NotifyType::ERROR_N:
            return LV_SYMBOL_CLOSE;
        default:
            return "";
    }
}

/* =============================================================================
 * SHOW NOTIFICATION
 * ========================================================================== */

void Notify::show(NotifyType type, const char* message, const uint8_t src[6]) {
    /*
     * A null message is treated as empty rather than rejected.
     *
     * strncpy(dst, nullptr, n) is undefined behaviour, not a no-op, and this
     * is a diagnostic path: it is reached precisely when something has already
     * gone wrong and a caller is reporting it, often with a string that came
     * from a lookup that failed. Crashing the panel while announcing a fault
     * turns a recoverable problem into a dead display.
     */
    if (message == nullptr) {
        message = "";
    }

    /* Add to queue */
    uint8_t next = (_head + 1) % NOTIFY_QUEUE;
    if (next == _tail) {
        /* Queue full — drop oldest */
        _tail = (_tail + 1) % NOTIFY_QUEUE;
    }

    NotifyEntry& entry = _queue[_head];
    entry.pending      = true;
    entry.type         = type;
    entry.created_us   = esp_timer_get_time();
    strncpy(entry.message, message, NOTIFY_MSG_LEN - 1);
    entry.message[NOTIFY_MSG_LEN - 1] = '\0';
    if (src)
        memcpy(entry.source_mac, src, 6);
    else
        memset(entry.source_mac, 0, 6);

    _head = next;

    /* Add to history */
    _history[_hist_head] = entry;
    _hist_head           = (_hist_head + 1) % (NOTIFY_QUEUE * 2);
    _hist_count++;

    /* Web push callback */
    if (_web_push_cb) {
        _web_push_cb(type, message);
    }

    ESP_LOGI(TAG, "[%s] %s",
             type == NotifyType::INFO      ? "INFO"
             : type == NotifyType::SUCCESS ? "OK"
             : type == NotifyType::WARNING ? "WARN"
                                           : "ERR",
             message);
}

/* Convenience methods */
void Notify::info(const char* msg, const uint8_t src[6]) {
    show(NotifyType::INFO, msg, src);
}
void Notify::success(const char* msg, const uint8_t src[6]) {
    show(NotifyType::SUCCESS, msg, src);
}
void Notify::warning(const char* msg, const uint8_t src[6]) {
    show(NotifyType::WARNING, msg, src);
}
void Notify::error(const char* msg, const uint8_t src[6]) {
    show(NotifyType::ERROR_N, msg, src);
}

/* =============================================================================
 * LVGL BANNER
 * ========================================================================== */

void Notify::showBanner(const NotifyEntry& entry) {
    dismissBanner();

    lv_obj_t* scr = lv_screen_active();

    _banner = lv_obj_create(scr);
    lv_obj_set_size(_banner, 300, 44);
    lv_obj_set_style_bg_color(_banner, typeColor(entry.type), 0);
    lv_obj_set_style_bg_opa(_banner, LV_OPA_90, 0);
    lv_obj_set_style_radius(_banner, 8, 0);
    lv_obj_set_style_border_width(_banner, 0, 0);
    lv_obj_set_style_pad_all(_banner, 8, 0);

    /* Start offscreen, animate down */
    lv_obj_set_pos(_banner, 10, -50);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, _banner);
    lv_anim_set_values(&a, -50, 5);
    lv_anim_set_duration(&a, 300);
    lv_anim_set_exec_cb(&a, [](void* obj, int32_t v) { lv_obj_set_y((lv_obj_t*)obj, v); });
    lv_anim_start(&a);

    /* Icon + message */
    lv_obj_t* icon = lv_label_create(_banner);
    lv_label_set_text(icon, typeIcon(entry.type));
    lv_obj_set_style_text_color(icon, lv_color_hex(0xffffff), 0);
    lv_obj_align(icon, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t* msg = lv_label_create(_banner);
    lv_label_set_text(msg, entry.message);
    lv_obj_set_style_text_color(msg, lv_color_hex(0xffffff), 0);
    lv_label_set_long_mode(msg, LV_LABEL_LONG_DOT);
    lv_obj_set_width(msg, 250);
    lv_obj_align(msg, LV_ALIGN_LEFT_MID, 24, 0);

    _showing       = true;
    _show_start_us = esp_timer_get_time();
}

void Notify::dismissBanner() {
    if (_banner) {
        lv_obj_delete(_banner);
        _banner = nullptr;
    }
    _showing = false;
}

/* =============================================================================
 * UPDATE (call from main loop ~100ms)
 * ========================================================================== */

void Notify::update() {
    /* Auto-dismiss current banner */
    if (_showing) {
        int64_t elapsed = esp_timer_get_time() - _show_start_us;
        if (elapsed > (int64_t)_duration_ms * 1000LL) {
            dismissBanner();
        }
        return; /* Don't show next until current is dismissed */
    }

    /* Show next from queue */
    if (_tail != _head) {
        NotifyEntry& entry = _queue[_tail];
        if (entry.pending) {
            showBanner(entry);
            entry.pending = false;
        }
        _tail = (_tail + 1) % NOTIFY_QUEUE;
    }
}

/* =============================================================================
 * QUERY (for web dashboard)
 * ========================================================================== */

uint8_t Notify::getRecent(NotifyEntry* out, uint8_t max_count) const {
    if (!out || max_count == 0)
        return 0;

    uint8_t count = 0;
    int idx       = (_hist_head + (NOTIFY_QUEUE * 2) - 1) % (NOTIFY_QUEUE * 2);

    for (int i = 0; i < (NOTIFY_QUEUE * 2) && count < max_count; i++) {
        if (_history[idx].message[0] != '\0') {
            out[count++] = _history[idx];
        }
        idx = (idx + (NOTIFY_QUEUE * 2) - 1) % (NOTIFY_QUEUE * 2);
    }
    return count;
}
