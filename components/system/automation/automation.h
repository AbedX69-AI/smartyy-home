/*
 * =============================================================================
 * FILE:        automation.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x) + host unit tests
 * =============================================================================
 *
 * Protocol v2 — mode-aware scene rules and scheduled tasks.
 *
 *   RuleEngine       "if the hallway sensor sees motion, turn on the light"
 *   TaskScheduler    "at 07:00, set the bedroom light to 50%"
 *
 * Both are UID-addressed and both know about room modes, which is the part
 * that makes them behave sensibly rather than fighting the user.
 *
 * =============================================================================
 * WHY MODE AWARENESS MATTERS
 * =============================================================================
 *
 * A motion rule that turns the hall light on is exactly right during the day
 * and exactly wrong at 3 a.m. when the room is in Sleep. Without mode
 * constraints the only options are to delete the rule every night or to live
 * with being blinded on the way to the bathroom.
 *
 * So a rule can declare the modes it is allowed to fire in:
 *
 *     rule.mode_specific = true;
 *     rule.allowed_modes[0] = MODE_ID_HOME;    // daytime only
 *
 * A rule with mode_specific false runs in every mode, which is the right
 * default for safety rules — "if smoke, unlock the doors" must not care what
 * mode the room happens to be in.
 *
 * =============================================================================
 * SCHEDULED TASKS AND OVERRIDE
 * =============================================================================
 *
 * A scheduled task usually wants to win. "At 07:00 turn on the bedroom light"
 * is a wake-up alarm, and Sleep mode saying "lights at 10%" must not veto it.
 *
 *     task.override_mode = true;
 *     task.override_ms   = 3600000;   // for an hour
 *
 * The override is registered with the ModeEngine, so the device shows as
 * drifted from its mode and re-applying the mode — or the override expiring —
 * snaps it back. That is the difference between an alarm and a mode change:
 * an alarm is temporary and the room remembers what it was supposed to be.
 *
 * A task with override_mode false is skipped while a mode disagrees with it,
 * which suits "at dusk, close the blinds" — sensible when someone is home,
 * pointless and noisy when the house is in Outside.
 *
 * =============================================================================
 */

#ifndef AUTOMATION_H
#define AUTOMATION_H

#include <cstdint>
#include <functional>

#include "esp_err.h"

#include "device_directory.h"
#include "protocol.h"
#include "protocol_types.h"
#include "registry_limits.h"
#include "room_modes.h"

/* ─── Limits ─────────────────────────────────────────────────────────────── */

/** Conditions that must all hold for a rule to fire. */
#define MAX_RULE_CONDITIONS 4

/** Commands a rule sends when it fires. */
#define MAX_RULE_ACTIONS 4

/** Modes a mode-specific rule may be restricted to. */
#define MAX_RULE_MODES 4

/** Commands a scheduled task sends. */
#define MAX_TASK_ACTIONS 4

/** Rule name buffer, including terminator. */
#define AUTOMATION_NAME_LEN 24

/* ─── Conditions ─────────────────────────────────────────────────────────── */

/** What a condition tests. */
enum class CondType : uint8_t {
    NONE           = 0,
    TEMP_ABOVE     = 1,  ///< float32 threshold, degrees C
    TEMP_BELOW     = 2,
    HUMIDITY_ABOVE = 3,  ///< float32 threshold, %RH
    HUMIDITY_BELOW = 4,
    MOTION         = 5,  ///< motion byte is non-zero
    NO_MOTION      = 6,
    LIGHT_ABOVE    = 7,  ///< light level byte
    LIGHT_BELOW    = 8,
    STATE_EQUALS   = 9,   ///< status byte at offset equals value
    DEVICE_OFFLINE = 10,  ///< the device has stopped reporting
};

/** One test against one device's reported state. */
struct __attribute__((packed)) RuleCondition {
    uint16_t uid         = UID_BROADCAST;  ///< Device to watch
    uint8_t type         = 0;              ///< CondType
    uint8_t offset       = 0;              ///< Status byte index, STATE_EQUALS
    uint8_t value        = 0;              ///< Expected byte, STATE_EQUALS
    uint8_t threshold[4] = {0};            ///< float32 for the analogue types
};

/** One command a rule or task sends. */
struct __attribute__((packed)) AutoAction {
    uint16_t uid          = UID_BROADCAST;
    uint8_t device_type   = 0;
    uint8_t function_code = 0;
    uint8_t param_len     = 0;
    uint8_t params[6]     = {0};
};

/* ─── Rules ──────────────────────────────────────────────────────────────── */

struct SceneRule {
    uint16_t rule_id               = 0;
    char name[AUTOMATION_NAME_LEN] = {0};

    RuleCondition conditions[MAX_RULE_CONDITIONS];
    uint8_t condition_count = 0;

    AutoAction actions[MAX_RULE_ACTIONS];
    uint8_t action_count = 0;

    /**
     * When true the rule only fires while the target room's active mode is in
     * allowed_modes. When false it fires in any mode — the right default for
     * safety rules, which must not be silenced by a mode change.
     */
    bool mode_specific                     = false;
    uint16_t allowed_modes[MAX_RULE_MODES] = {0};
    uint8_t allowed_mode_count             = 0;

    /** Room whose mode gates this rule. UID_NONE means "not room scoped". */
    uint16_t room_uid = UID_NONE;

    /** Fire once until the conditions stop holding, rather than every tick. */
    bool one_shot = true;

    bool enabled = true;
    bool fired   = false;  ///< Latched for one_shot; cleared when conditions clear
    bool used    = false;
};

/* ─── Scheduled tasks ────────────────────────────────────────────────────── */

enum class TaskType : uint8_t {
    DAILY    = 0,  ///< Every day at hour:minute
    INTERVAL = 1,  ///< Every interval_s seconds
    ONE_SHOT = 2,  ///< Once, at hour:minute, then disabled
};

struct ScheduledTask {
    uint16_t task_id               = 0;
    char name[AUTOMATION_NAME_LEN] = {0};

    uint8_t type        = 0;  ///< TaskType
    uint8_t hour        = 0;
    uint8_t minute      = 0;
    uint32_t interval_s = 0;  ///< INTERVAL only

    AutoAction actions[MAX_TASK_ACTIONS];
    uint8_t action_count = 0;

    /**
     * True: run regardless of the room's mode, and register an override so the
     * device shows as drifted and snaps back later. False: skip while a mode
     * is active that disagrees.
     */
    bool override_mode   = true;
    uint32_t override_ms = 0;  ///< 0 = until the mode is next applied

    uint16_t room_uid = UID_NONE;

    bool enabled         = true;
    bool fired_today     = false;
    uint32_t last_run_ms = 0;  ///< INTERVAL bookkeeping
    bool used            = false;
};

/* ─── Engine ─────────────────────────────────────────────────────────────── */

/** Fired when a rule's actions are dispatched. */
using RuleFiredFn = std::function<void(uint16_t rule_id, uint8_t actions_sent)>;

/** Fired when a task runs. */
using TaskRanFn = std::function<void(uint16_t task_id, uint8_t actions_sent)>;

class AutomationEngine {
public:
    static AutomationEngine& instance();

    AutomationEngine(const AutomationEngine&)            = delete;
    AutomationEngine& operator=(const AutomationEngine&) = delete;

    esp_err_t begin();

    /* ─── Rules ────────────────────────────────────────────────────────── */

    /**
     * @brief Add a rule.
     * @return Its id, or 0 if the table is full.
     */
    uint16_t addRule(const SceneRule& rule);

    esp_err_t removeRule(uint16_t rule_id);
    esp_err_t enableRule(uint16_t rule_id, bool enabled);
    const SceneRule* findRule(uint16_t rule_id) const;
    uint16_t ruleCount() const;
    void clearRules();

    /**
     * @brief Evaluate every rule against current device state.
     *
     * Reads state from the ModeEngine's cache, so it works from heartbeats
     * with no extra traffic. Call periodically, and after any state report.
     *
     * @return Number of rules that fired.
     */
    uint8_t evaluateRules();

    /**
     * @brief Would @p rule be allowed to fire right now?
     *
     * Exposed for the UI ("this rule is dormant in Sleep") and heavily tested,
     * because it is where mode gating actually happens.
     */
    bool ruleAllowedInCurrentMode(const SceneRule& rule) const;

    /* ─── Tasks ────────────────────────────────────────────────────────── */

    uint16_t addTask(const ScheduledTask& task);
    esp_err_t removeTask(uint16_t task_id);
    esp_err_t enableTask(uint16_t task_id, bool enabled);
    const ScheduledTask* findTask(uint16_t task_id) const;
    uint16_t taskCount() const;
    void clearTasks();

    /**
     * @brief Tell the scheduler what time it is.
     *
     * There is no RTC on most of these boards, so wall-clock time arrives from
     * SNTP or a controller. Until this is called, DAILY and ONE_SHOT tasks do
     * not run — firing "07:00 wake up" at an unknown time would be worse than
     * not firing it.
     */
    void setTime(uint8_t hour, uint8_t minute);

    bool isTimeSet() const { return _time_set; }

    /**
     * @brief Run any tasks that are due.
     * @return Number of tasks that ran.
     */
    uint8_t runDueTasks();

    /** @brief Clear the daily latch. Call at midnight. */
    void newDay();

    /**
     * @brief Expire scheduler overrides whose duration has elapsed.
     *
     * An expired override snaps its room back to the active mode, which is
     * what makes a wake-up alarm temporary rather than a silent mode change.
     *
     * @return Number of rooms snapped back.
     */
    uint8_t expireOverrides();

    /* ─── Diagnostics ──────────────────────────────────────────────────── */

    struct Stats {
        uint32_t rules_fired       = 0;
        uint32_t rules_suppressed  = 0;  ///< Blocked by mode
        uint32_t tasks_run         = 0;
        uint32_t tasks_skipped     = 0;  ///< Blocked by mode
        uint32_t actions_sent      = 0;
        uint32_t overrides_expired = 0;
    };
    const Stats& stats() const { return _stats; }

    void setRuleFiredCallback(RuleFiredFn fn) { _on_rule = std::move(fn); }
    void setTaskRanCallback(TaskRanFn fn) { _on_task = std::move(fn); }

private:
    AutomationEngine() = default;

    SceneRule* ruleSlot();
    ScheduledTask* taskSlot();
    SceneRule* findRuleMutable(uint16_t rule_id);
    ScheduledTask* findTaskMutable(uint16_t task_id);

    bool conditionHolds(const RuleCondition& cond) const;
    uint8_t dispatch(const AutoAction* actions, uint8_t count, bool register_override);

    /** A room whose mode is temporarily overridden by a scheduled task. */
    struct ActiveOverride {
        uint16_t room_uid = UID_NONE;
        uint32_t until_ms = 0;
        bool used         = false;
    };

    SceneRule _rules[MAX_RULES];
    ScheduledTask _tasks[MAX_TASKS];
    ActiveOverride _overrides[MAX_TASKS];

    uint16_t _next_rule_id = 1;
    uint16_t _next_task_id = 1;
    uint8_t _hour          = 0;
    uint8_t _minute        = 0;
    bool _time_set         = false;
    bool _ready            = false;
    Stats _stats;

    RuleFiredFn _on_rule;
    TaskRanFn _on_task;
};

#endif /* AUTOMATION_H */
