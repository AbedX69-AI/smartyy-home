/*
 * =============================================================================
 * FILE:        scheduler.cpp
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * =============================================================================
 */

#include "scheduler.h"

static const char* TAG = "Scheduler";

/* =============================================================================
 * SINGLETON
 * ========================================================================== */

Scheduler& Scheduler::instance() {
    static Scheduler inst;
    return inst;
}

Scheduler::Scheduler()
    : _time_set(false)
    , _time_base_us(0)
    , _time_base_sec(0)
{
    memset(_tasks, 0, sizeof(_tasks));
}

esp_err_t Scheduler::begin() {
    ESP_LOGI(TAG, "Scheduler ready (max %d tasks)", MAX_TASKS);
    return ESP_OK;
}

/* =============================================================================
 * ADD TASKS
 * ========================================================================== */

int Scheduler::addInterval(const char* name, uint32_t interval_sec,
                             TaskCallback cb) {
    for (int i = 0; i < MAX_TASKS; i++) {
        if (!_tasks[i].active) {
            _tasks[i].active = true;
            _tasks[i].type = TaskType::INTERVAL;
            _tasks[i].callback = cb;
            _tasks[i].interval_sec = interval_sec;
            _tasks[i].last_fire_us = esp_timer_get_time();
            strncpy(_tasks[i].name, name, sizeof(_tasks[i].name) - 1);

            ESP_LOGI(TAG, "Task #%d: \"%s\" every %lus", i, name,
                     (unsigned long)interval_sec);
            return i;
        }
    }
    ESP_LOGW(TAG, "Task table full");
    return -1;
}

int Scheduler::addTimeOfDay(const char* name, uint8_t hour, uint8_t minute,
                              TaskCallback cb) {
    for (int i = 0; i < MAX_TASKS; i++) {
        if (!_tasks[i].active) {
            _tasks[i].active = true;
            _tasks[i].type = TaskType::TIME_OF_DAY;
            _tasks[i].callback = cb;
            _tasks[i].hour = hour;
            _tasks[i].minute = minute;
            _tasks[i].fired_today = false;
            strncpy(_tasks[i].name, name, sizeof(_tasks[i].name) - 1);

            ESP_LOGI(TAG, "Task #%d: \"%s\" at %02d:%02d", i, name, hour, minute);
            return i;
        }
    }
    return -1;
}

int Scheduler::addOneShot(const char* name, uint32_t delay_sec,
                            TaskCallback cb) {
    for (int i = 0; i < MAX_TASKS; i++) {
        if (!_tasks[i].active) {
            _tasks[i].active = true;
            _tasks[i].type = TaskType::ONE_SHOT;
            _tasks[i].callback = cb;
            _tasks[i].fire_at_us = esp_timer_get_time() +
                                    (int64_t)delay_sec * 1000000LL;
            strncpy(_tasks[i].name, name, sizeof(_tasks[i].name) - 1);

            ESP_LOGI(TAG, "Task #%d: \"%s\" in %lus (one-shot)", i, name,
                     (unsigned long)delay_sec);
            return i;
        }
    }
    return -1;
}

/* =============================================================================
 * REMOVE
 * ========================================================================== */

void Scheduler::removeTask(int index) {
    if (index >= 0 && index < MAX_TASKS) {
        ESP_LOGI(TAG, "Task #%d removed: \"%s\"", index, _tasks[index].name);
        memset(&_tasks[index], 0, sizeof(ScheduledTask));
    }
}

void Scheduler::clearAll() {
    memset(_tasks, 0, sizeof(_tasks));
    ESP_LOGI(TAG, "All tasks cleared");
}

/* =============================================================================
 * TIME MANAGEMENT
 * ========================================================================== */

void Scheduler::setTime(uint8_t hour, uint8_t minute, uint8_t second) {
    _time_base_us = esp_timer_get_time();
    _time_base_sec = hour * 3600 + minute * 60 + second;
    _time_set = true;

    ESP_LOGI(TAG, "Clock set: %02d:%02d:%02d", hour, minute, second);

    /* Reset fired_today for all TIME_OF_DAY tasks */
    for (auto& task : _tasks) {
        if (task.active && task.type == TaskType::TIME_OF_DAY) {
            task.fired_today = false;
        }
    }
}

int Scheduler::getCurrentHour() const {
    if (!_time_set) return -1;
    int64_t elapsed_us = esp_timer_get_time() - _time_base_us;
    uint32_t elapsed_sec = (uint32_t)(elapsed_us / 1000000LL);
    uint32_t current_sec = (_time_base_sec + elapsed_sec) % 86400;
    return current_sec / 3600;
}

int Scheduler::getCurrentMinute() const {
    if (!_time_set) return -1;
    int64_t elapsed_us = esp_timer_get_time() - _time_base_us;
    uint32_t elapsed_sec = (uint32_t)(elapsed_us / 1000000LL);
    uint32_t current_sec = (_time_base_sec + elapsed_sec) % 86400;
    return (current_sec % 3600) / 60;
}

bool Scheduler::isTimeSet() const { return _time_set; }

/* =============================================================================
 * TICK — EVALUATE ALL TASKS
 * ========================================================================== */

void Scheduler::tick() {
    int64_t now = esp_timer_get_time();

    for (int i = 0; i < MAX_TASKS; i++) {
        ScheduledTask& task = _tasks[i];
        if (!task.active) continue;

        switch (task.type) {

            case TaskType::INTERVAL: {
                int64_t elapsed = now - task.last_fire_us;
                if (elapsed >= (int64_t)task.interval_sec * 1000000LL) {
                    ESP_LOGD(TAG, "▶ Interval: \"%s\"", task.name);
                    if (task.callback) task.callback();
                    task.last_fire_us = now;
                }
                break;
            }

            case TaskType::TIME_OF_DAY: {
                if (!_time_set) break;

                int cur_h = getCurrentHour();
                int cur_m = getCurrentMinute();

                if (cur_h == task.hour && cur_m == task.minute) {
                    if (!task.fired_today) {
                        ESP_LOGI(TAG, "▶ TimeOfDay: \"%s\" (%02d:%02d)",
                                 task.name, task.hour, task.minute);
                        if (task.callback) task.callback();
                        task.fired_today = true;
                    }
                } else {
                    /* Reset for next day */
                    task.fired_today = false;
                }
                break;
            }

            case TaskType::ONE_SHOT: {
                if (now >= task.fire_at_us) {
                    ESP_LOGI(TAG, "▶ OneShot: \"%s\"", task.name);
                    if (task.callback) task.callback();
                    /* Auto-remove */
                    memset(&task, 0, sizeof(ScheduledTask));
                }
                break;
            }

            default:
                break;
        }
    }
}

/* =============================================================================
 * QUERY
 * ========================================================================== */

uint8_t Scheduler::getTaskCount() const {
    uint8_t count = 0;
    for (const auto& t : _tasks) {
        if (t.active) count++;
    }
    return count;
}

const ScheduledTask* Scheduler::getTask(int index) const {
    if (index >= 0 && index < MAX_TASKS && _tasks[index].active)
        return &_tasks[index];
    return nullptr;
}
