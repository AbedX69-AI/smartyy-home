/*
 * =============================================================================
 * FILE:        scene_engine.h
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x)
 * =============================================================================
 * 
 * Scene Engine — Simple IF/THEN automation rules.
 * 
 * Runs on the controller. Evaluates conditions against live device
 * state and fires actions when conditions are met.
 * 
 * =============================================================================
 * BEGINNER'S GUIDE
 * =============================================================================
 * 
 * A "scene rule" is:
 * 
 *     IF <condition>  THEN <action>
 * 
 * Examples:
 *     IF temp > 30°C         THEN turn on fan socket
 *     IF light is off        THEN set garage to closed
 *     IF sensor goes offline THEN send alert
 *     IF time = 22:00        THEN turn off all lights
 * 
 * CONDITIONS:
 *     TEMP_ABOVE(value)    — sensor temp exceeds threshold
 *     TEMP_BELOW(value)    — sensor temp drops below threshold
 *     DEVICE_ONLINE(role)  — specific device type came online
 *     DEVICE_OFFLINE(role) — specific device type went offline
 *     STATE_ON(role)       — device reports ON
 *     STATE_OFF(role)      — device reports OFF
 * 
 * ACTIONS:
 *     CMD_ON(role)         — send ON to first device of role
 *     CMD_OFF(role)        — send OFF
 *     CMD_TOGGLE(role)     — send TOGGLE
 *     CMD_LEVEL(role, val) — set brightness level
 *     GARAGE_OPEN          — open garage
 *     GARAGE_CLOSE         — close garage
 * 
 * Rules are stored in RAM (max 16). Could be persisted to NVS later.
 * 
 * =============================================================================
 * USAGE
 * =============================================================================
 * 
 *     SceneEngine& scenes = SceneEngine::instance();
 *     scenes.begin();
 * 
 *     // If temp > 30 → turn on socket (fan)
 *     scenes.addRule(
 *         Condition::tempAbove(30.0f),
 *         Action::cmdOn(DeviceRole::SOCKET)
 *     );
 * 
 *     // If sensor offline → close garage (safety)
 *     scenes.addRule(
 *         Condition::deviceOffline(DeviceRole::SENSOR),
 *         Action::garageClose()
 *     );
 * 
 *     // Call evaluate() periodically (every few seconds)
 *     scenes.evaluate();
 * 
 * =============================================================================
 */

#ifndef SCENE_ENGINE_H
#define SCENE_ENGINE_H

#include <cstdint>
#include <cstring>
#include "esp_err.h"
#include "esp_log.h"
#include "device_registry.h"
#include "message_protocol.h"

/* ─── Constants ──────────────────────────────────────────────────────────── */

#define MAX_RULES   16

/* ─── Condition Types ────────────────────────────────────────────────────── */

enum class CondType : uint8_t {
    NONE,
    TEMP_ABOVE,         ///< Temperature exceeds threshold
    TEMP_BELOW,         ///< Temperature drops below threshold
    HUMIDITY_ABOVE,
    HUMIDITY_BELOW,
    DEVICE_ONLINE,      ///< Device of role came online
    DEVICE_OFFLINE,     ///< Device of role went offline
    STATE_ON,           ///< Device of role is reporting ON
    STATE_OFF,          ///< Device of role is reporting OFF
};

struct Condition {
    CondType    type;
    DeviceRole  target_role;
    float       threshold;

    static Condition tempAbove(float t) {
        return { CondType::TEMP_ABOVE, DeviceRole::SENSOR, t };
    }
    static Condition tempBelow(float t) {
        return { CondType::TEMP_BELOW, DeviceRole::SENSOR, t };
    }
    static Condition humAbove(float h) {
        return { CondType::HUMIDITY_ABOVE, DeviceRole::SENSOR, h };
    }
    static Condition humBelow(float h) {
        return { CondType::HUMIDITY_BELOW, DeviceRole::SENSOR, h };
    }
    static Condition deviceOnline(DeviceRole r) {
        return { CondType::DEVICE_ONLINE, r, 0 };
    }
    static Condition deviceOffline(DeviceRole r) {
        return { CondType::DEVICE_OFFLINE, r, 0 };
    }
    static Condition stateOn(DeviceRole r) {
        return { CondType::STATE_ON, r, 0 };
    }
    static Condition stateOff(DeviceRole r) {
        return { CondType::STATE_OFF, r, 0 };
    }
};

/* ─── Action Types ───────────────────────────────────────────────────────── */

enum class ActType : uint8_t {
    NONE,
    CMD_ON,
    CMD_OFF,
    CMD_TOGGLE,
    CMD_LEVEL,
    GARAGE_OPEN,
    GARAGE_CLOSE,
    GARAGE_STOP,
};

struct Action {
    ActType     type;
    DeviceRole  target_role;
    uint8_t     value;          ///< For CMD_LEVEL

    static Action cmdOn(DeviceRole r) {
        return { ActType::CMD_ON, r, 0 };
    }
    static Action cmdOff(DeviceRole r) {
        return { ActType::CMD_OFF, r, 0 };
    }
    static Action cmdToggle(DeviceRole r) {
        return { ActType::CMD_TOGGLE, r, 0 };
    }
    static Action cmdLevel(DeviceRole r, uint8_t level) {
        return { ActType::CMD_LEVEL, r, level };
    }
    static Action garageOpen() {
        return { ActType::GARAGE_OPEN, DeviceRole::GARAGE, 0 };
    }
    static Action garageClose() {
        return { ActType::GARAGE_CLOSE, DeviceRole::GARAGE, 0 };
    }
};

/* ─── Rule ───────────────────────────────────────────────────────────────── */

struct SceneRule {
    bool        active;
    bool        fired;          ///< Has this rule already triggered?
    bool        one_shot;       ///< Only fire once until condition resets
    char        name[20];
    Condition   condition;
    Action      action;
};

/* ─── Main Class ─────────────────────────────────────────────────────────── */

class SceneEngine {
public:
    static SceneEngine& instance();
    SceneEngine(const SceneEngine&) = delete;
    SceneEngine& operator=(const SceneEngine&) = delete;

    esp_err_t begin();

    /**
     * @brief Add an automation rule.
     * @param cond      Trigger condition
     * @param act       Action to perform
     * @param name      Human-readable name (for logging)
     * @param one_shot  Only fire once per condition edge (default: true)
     * @return Rule index, or -1 if full
     */
    int addRule(Condition cond, Action act,
                const char* name = "Rule", bool one_shot = true);

    /** @brief Remove a rule by index */
    void removeRule(int index);

    /** @brief Clear all rules */
    void clearRules();

    /**
     * @brief Evaluate all rules against current state.
     * Call this every few seconds from the main loop.
     * 
     * @param temp       Current temperature reading
     * @param humidity   Current humidity reading
     * @param light_on   Is the light currently on?
     */
    void evaluate(float temp, float humidity, bool light_on);

    /** @brief Get number of active rules */
    uint8_t getRuleCount() const;

    /** @brief Get rule by index */
    const SceneRule* getRule(int index) const;

    /**
     * @brief Manually fire the action of rule @p index (scene preset button).
     *
     * @note Logs a warning and does nothing if no rule exists at that index.
     */
    void triggerScene(uint8_t index);

    /**
     * @brief Periodic tick — call from the main loop.
     *
     * @note Currently a no-op placeholder; rule evaluation happens in
     * evaluate() which needs current sensor state from the caller.
     */
    void update() {}

private:
    SceneEngine();
    ~SceneEngine() = default;

    bool checkCondition(const Condition& cond, float temp, float humidity,
                         bool light_on);
    void executeAction(const Action& act);

    SceneRule _rules[MAX_RULES];
};

#endif // SCENE_ENGINE_H
