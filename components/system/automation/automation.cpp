/*
 * =============================================================================
 * FILE:        automation.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — mode-aware scene rules and scheduled tasks.
 *
 * =============================================================================
 */

#include "automation.h"

#include <cstdio>
#include <cstring>

#include "esp_log.h"
#include "esp_timer.h"

#include "room_directory.h"

static const char* TAG = "automation";

static inline uint32_t nowMs() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

AutomationEngine& AutomationEngine::instance() {
    static AutomationEngine inst;
    return inst;
}

esp_err_t AutomationEngine::begin() {
    clearRules();
    clearTasks();
    for (auto& o : _overrides) {
        o = ActiveOverride{};
    }
    _next_rule_id = 1;
    _next_task_id = 1;
    _time_set     = false;
    _ready        = true;
    _stats        = Stats{};
    ESP_LOGI(TAG, "automation up (%u rules, %u tasks)", static_cast<unsigned>(MAX_RULES),
             static_cast<unsigned>(MAX_TASKS));
    return ESP_OK;
}

/* ─── Slots ──────────────────────────────────────────────────────────────── */

SceneRule* AutomationEngine::ruleSlot() {
    for (auto& r : _rules) {
        if (!r.used) {
            return &r;
        }
    }
    return nullptr;
}

ScheduledTask* AutomationEngine::taskSlot() {
    for (auto& t : _tasks) {
        if (!t.used) {
            return &t;
        }
    }
    return nullptr;
}

SceneRule* AutomationEngine::findRuleMutable(uint16_t rule_id) {
    for (auto& r : _rules) {
        if (r.used && r.rule_id == rule_id) {
            return &r;
        }
    }
    return nullptr;
}

ScheduledTask* AutomationEngine::findTaskMutable(uint16_t task_id) {
    for (auto& t : _tasks) {
        if (t.used && t.task_id == task_id) {
            return &t;
        }
    }
    return nullptr;
}

const SceneRule* AutomationEngine::findRule(uint16_t rule_id) const {
    return const_cast<AutomationEngine*>(this)->findRuleMutable(rule_id);
}

const ScheduledTask* AutomationEngine::findTask(uint16_t task_id) const {
    return const_cast<AutomationEngine*>(this)->findTaskMutable(task_id);
}

uint16_t AutomationEngine::ruleCount() const {
    uint16_t n = 0;
    for (const auto& r : _rules) {
        if (r.used) {
            n++;
        }
    }
    return n;
}

uint16_t AutomationEngine::taskCount() const {
    uint16_t n = 0;
    for (const auto& t : _tasks) {
        if (t.used) {
            n++;
        }
    }
    return n;
}

void AutomationEngine::clearRules() {
    for (auto& r : _rules) {
        r = SceneRule{};
    }
}

void AutomationEngine::clearTasks() {
    for (auto& t : _tasks) {
        t = ScheduledTask{};
    }
}

/* ─── Rules ──────────────────────────────────────────────────────────────── */

uint16_t AutomationEngine::addRule(const SceneRule& rule) {
    if (!_ready) {
        return 0;
    }
    SceneRule* slot = ruleSlot();
    if (slot == nullptr) {
        ESP_LOGE(TAG, "rule table full (%u)", static_cast<unsigned>(MAX_RULES));
        return 0;
    }

    *slot         = rule;
    slot->rule_id = _next_rule_id++;
    slot->fired   = false;
    slot->used    = true;
    if (slot->condition_count > MAX_RULE_CONDITIONS) {
        slot->condition_count = MAX_RULE_CONDITIONS;
    }
    if (slot->action_count > MAX_RULE_ACTIONS) {
        slot->action_count = MAX_RULE_ACTIONS;
    }
    if (slot->allowed_mode_count > MAX_RULE_MODES) {
        slot->allowed_mode_count = MAX_RULE_MODES;
    }

    ESP_LOGI(TAG, "rule %u '%s': %u conditions, %u actions%s", slot->rule_id, slot->name,
             slot->condition_count, slot->action_count,
             slot->mode_specific ? ", mode-specific" : "");
    return slot->rule_id;
}

esp_err_t AutomationEngine::removeRule(uint16_t rule_id) {
    SceneRule* r = findRuleMutable(rule_id);
    if (r == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    *r = SceneRule{};
    return ESP_OK;
}

esp_err_t AutomationEngine::enableRule(uint16_t rule_id, bool enabled) {
    SceneRule* r = findRuleMutable(rule_id);
    if (r == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    r->enabled = enabled;
    if (!enabled) {
        r->fired = false; /* so it can fire again when re-enabled */
    }
    return ESP_OK;
}

bool AutomationEngine::ruleAllowedInCurrentMode(const SceneRule& rule) const {
    /*
     * A rule that is not mode-specific runs in every mode. This is the default
     * and the right one for safety rules - "if smoke, unlock the doors" must
     * not be silenced because someone put the house in Sleep.
     */
    if (!rule.mode_specific) {
        return true;
    }
    if (!uidIsAssignable(rule.room_uid)) {
        /* Mode-specific but not scoped to a room: nothing to compare against,
         * so allow it rather than making it permanently dormant. */
        return true;
    }

    const RoomEntry* room = RoomDirectory::instance().find(rule.room_uid);
    if (room == nullptr || room->current_mode == MODE_NONE) {
        /*
         * No mode is applied. A mode-specific rule is asking "only in these
         * modes", and "no mode" is not one of them - allowing it here would
         * make a Sleep-only rule fire in a room nobody has configured.
         */
        return false;
    }

    for (uint8_t i = 0; i < rule.allowed_mode_count; i++) {
        if (rule.allowed_modes[i] == room->current_mode) {
            return true;
        }
    }
    return false;
}

bool AutomationEngine::conditionHolds(const RuleCondition& cond) const {
    const CondType type = static_cast<CondType>(cond.type);
    if (type == CondType::NONE) {
        return false;
    }

    /* Liveness is answered by the directory, not by cached readings. */
    if (type == CondType::DEVICE_OFFLINE) {
        const DeviceEntry* e = DeviceDirectory::instance().find(cond.uid);
        return e != nullptr && !e->isOnline();
    }

    const CachedState* c = ModeEngine::instance().cachedState(cond.uid);
    if (c == nullptr || c->len == 0) {
        /*
         * Never reported. A condition on unknown state must be false, not
         * true: a motion rule that fires because it has no idea whether there
         * is motion would turn lights on at random.
         */
        return false;
    }

    switch (type) {
        case CondType::TEMP_ABOVE:
        case CondType::TEMP_BELOW: {
            /* SENSOR STATE_RESPONSE: [temp f32][humidity f32][motion][light] */
            if (c->len < 4)
                return false;
            const float temp = protoGetF32(c->data);
            const float th   = protoGetF32(cond.threshold);
            return (type == CondType::TEMP_ABOVE) ? (temp > th) : (temp < th);
        }
        case CondType::HUMIDITY_ABOVE:
        case CondType::HUMIDITY_BELOW: {
            if (c->len < 8)
                return false;
            const float hum = protoGetF32(c->data + 4);
            const float th  = protoGetF32(cond.threshold);
            return (type == CondType::HUMIDITY_ABOVE) ? (hum > th) : (hum < th);
        }
        case CondType::MOTION:
            if (c->len < 9)
                return false;
            return c->data[8] != 0;
        case CondType::NO_MOTION:
            if (c->len < 9)
                return false;
            return c->data[8] == 0;
        case CondType::LIGHT_ABOVE:
            if (c->len < 10)
                return false;
            return c->data[9] > cond.value;
        case CondType::LIGHT_BELOW:
            if (c->len < 10)
                return false;
            return c->data[9] < cond.value;
        case CondType::STATE_EQUALS:
            if (cond.offset >= c->len)
                return false;
            return c->data[cond.offset] == cond.value;
        default:
            return false;
    }
}

uint8_t AutomationEngine::dispatch(const AutoAction* actions, uint8_t count,
                                   bool register_override) {
    Protocol& proto      = Protocol::instance();
    DeviceDirectory& dir = DeviceDirectory::instance();
    uint8_t sent         = 0;

    for (uint8_t i = 0; i < count; i++) {
        const AutoAction& a = actions[i];
        if (!uidIsAssignable(a.uid)) {
            continue;
        }

        const DeviceEntry* e = dir.find(a.uid);
        if (e == nullptr || !e->isOnline()) {
            /* Skip rather than block. send() would walk the whole fallback
             * chain for a device known to be down, stalling every remaining
             * action behind it. */
            continue;
        }

        const esp_err_t rc = proto.send(a.uid, static_cast<DeviceType>(a.device_type),
                                        a.function_code, a.params, a.param_len);
        if (rc != ESP_OK) {
            ESP_LOGD(TAG, "action to 0x%04X failed: %s", a.uid, esp_err_to_name(rc));
            continue;
        }
        sent++;
        _stats.actions_sent++;

        if (register_override) {
            /*
             * Tell the mode engine the device has been moved off its target.
             * This is what makes a scheduled override visible in the UI and
             * reversible by re-applying the mode - the difference between a
             * temporary alarm and a silent, permanent change.
             */
            ModeEngine::instance().noteUserCommand(a.uid, a.function_code, a.params, a.param_len);
        }
    }
    return sent;
}

uint8_t AutomationEngine::evaluateRules() {
    if (!_ready) {
        return 0;
    }
    uint8_t fired = 0;

    for (auto& r : _rules) {
        if (!r.used || !r.enabled || r.condition_count == 0) {
            continue;
        }

        /* Every condition must hold. */
        bool all = true;
        for (uint8_t i = 0; i < r.condition_count && all; i++) {
            all = conditionHolds(r.conditions[i]);
        }

        if (!all) {
            /* Conditions cleared: re-arm a one-shot rule. */
            r.fired = false;
            continue;
        }

        if (r.one_shot && r.fired) {
            continue;
        }

        if (!ruleAllowedInCurrentMode(r)) {
            /*
             * Dormant, not broken. The rule stays armed so it fires the moment
             * the room returns to a mode it is allowed in.
             */
            _stats.rules_suppressed++;
            ESP_LOGD(TAG, "rule %u '%s' dormant in the current mode", r.rule_id, r.name);
            continue;
        }

        const uint8_t sent = dispatch(r.actions, r.action_count,
                                      /*register_override=*/false);
        r.fired            = true;
        fired++;
        _stats.rules_fired++;

        ESP_LOGI(TAG, "rule %u '%s' fired: %u/%u actions", r.rule_id, r.name, sent, r.action_count);
        if (_on_rule) {
            _on_rule(r.rule_id, sent);
        }
    }
    return fired;
}

/* ─── Tasks ──────────────────────────────────────────────────────────────── */

uint16_t AutomationEngine::addTask(const ScheduledTask& task) {
    if (!_ready) {
        return 0;
    }
    ScheduledTask* slot = taskSlot();
    if (slot == nullptr) {
        ESP_LOGE(TAG, "task table full (%u)", static_cast<unsigned>(MAX_TASKS));
        return 0;
    }

    *slot             = task;
    slot->task_id     = _next_task_id++;
    slot->fired_today = false;
    slot->last_run_ms = nowMs();
    slot->used        = true;
    if (slot->action_count > MAX_TASK_ACTIONS) {
        slot->action_count = MAX_TASK_ACTIONS;
    }

    ESP_LOGI(TAG, "task %u '%s' added", slot->task_id, slot->name);
    return slot->task_id;
}

esp_err_t AutomationEngine::removeTask(uint16_t task_id) {
    ScheduledTask* t = findTaskMutable(task_id);
    if (t == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    *t = ScheduledTask{};
    return ESP_OK;
}

esp_err_t AutomationEngine::enableTask(uint16_t task_id, bool enabled) {
    ScheduledTask* t = findTaskMutable(task_id);
    if (t == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    t->enabled = enabled;
    return ESP_OK;
}

void AutomationEngine::setTime(uint8_t hour, uint8_t minute) {
    if (hour > 23 || minute > 59) {
        ESP_LOGW(TAG, "ignoring impossible time %02u:%02u", hour, minute);
        return;
    }
    /* Crossing midnight re-arms the daily tasks without needing a separate
     * newDay() call from whoever owns the clock. */
    if (_time_set && hour < _hour) {
        newDay();
    }
    _hour     = hour;
    _minute   = minute;
    _time_set = true;
}

void AutomationEngine::newDay() {
    for (auto& t : _tasks) {
        t.fired_today = false;
    }
    ESP_LOGD(TAG, "daily tasks re-armed");
}

uint8_t AutomationEngine::runDueTasks() {
    if (!_ready) {
        return 0;
    }
    const uint32_t now = nowMs();
    uint8_t ran        = 0;

    for (auto& t : _tasks) {
        if (!t.used || !t.enabled || t.action_count == 0) {
            continue;
        }

        bool due = false;
        switch (static_cast<TaskType>(t.type)) {
            case TaskType::DAILY:
            case TaskType::ONE_SHOT:
                /*
                 * Without a wall clock, firing "07:00 wake up" at an unknown
                 * time is worse than not firing it at all.
                 */
                if (!_time_set || t.fired_today) {
                    break;
                }
                due = (t.hour == _hour && t.minute == _minute);
                break;

            case TaskType::INTERVAL:
                if (t.interval_s == 0) {
                    break;
                }
                due = (now - t.last_run_ms) >= (t.interval_s * 1000u);
                break;
        }

        if (!due) {
            continue;
        }

        /*
         * A task that does not override yields to the room's mode. Suits
         * "at dusk close the blinds" - sensible when someone is home, noise
         * when the house is in Outside.
         */
        if (!t.override_mode && uidIsAssignable(t.room_uid)) {
            const RoomEntry* room = RoomDirectory::instance().find(t.room_uid);
            if (room != nullptr && room->current_mode != MODE_NONE) {
                _stats.tasks_skipped++;
                ESP_LOGD(TAG, "task %u '%s' yields to the active mode", t.task_id, t.name);
                t.fired_today = true; /* do not retry every tick this minute */
                continue;
            }
        }

        const uint8_t sent = dispatch(t.actions, t.action_count,
                                      /*register_override=*/t.override_mode);
        t.fired_today      = true;
        t.last_run_ms      = now;
        ran++;
        _stats.tasks_run++;

        /* Remember a time-limited override so it can be undone later. */
        if (t.override_mode && t.override_ms > 0 && uidIsAssignable(t.room_uid)) {
            for (auto& o : _overrides) {
                if (!o.used) {
                    o.room_uid = t.room_uid;
                    o.until_ms = now + t.override_ms;
                    o.used     = true;
                    break;
                }
            }
        }

        if (static_cast<TaskType>(t.type) == TaskType::ONE_SHOT) {
            t.enabled = false;
        }

        ESP_LOGI(TAG, "task %u '%s' ran: %u/%u actions", t.task_id, t.name, sent, t.action_count);
        if (_on_task) {
            _on_task(t.task_id, sent);
        }
    }
    return ran;
}

uint8_t AutomationEngine::expireOverrides() {
    if (!_ready) {
        return 0;
    }
    const uint32_t now = nowMs();
    uint8_t snapped    = 0;

    for (auto& o : _overrides) {
        if (!o.used || now < o.until_ms) {
            continue;
        }
        /*
         * The override has run its course. Snapping the room back to its
         * active mode is what makes a wake-up alarm temporary: the room
         * remembers what it was supposed to be, and returns to it.
         */
        const uint16_t room = o.room_uid;
        o                   = ActiveOverride{};

        if (ModeEngine::instance().snapBack(room) == ESP_OK) {
            snapped++;
            _stats.overrides_expired++;
            ESP_LOGI(TAG, "override on room 0x%04X expired, snapped back", room);
        }
    }
    return snapped;
}
