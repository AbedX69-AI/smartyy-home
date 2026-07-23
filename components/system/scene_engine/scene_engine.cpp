/*
 * =============================================================================
 * FILE:        scene_engine.cpp
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * =============================================================================
 */

#include "scene_engine.h"

static const char* TAG = "SceneEng";

/* =============================================================================
 * SINGLETON
 * ========================================================================== */

SceneEngine& SceneEngine::instance() {
    static SceneEngine inst;
    return inst;
}

SceneEngine::SceneEngine() {
    memset(_rules, 0, sizeof(_rules));
}

esp_err_t SceneEngine::begin() {
    ESP_LOGI(TAG, "Scene Engine ready (max %d rules)", MAX_RULES);
    return ESP_OK;
}

/* =============================================================================
 * RULE MANAGEMENT
 * ========================================================================== */

int SceneEngine::addRule(Condition cond, Action act,
                          const char* name, bool one_shot) {
    for (int i = 0; i < MAX_RULES; i++) {
        if (!_rules[i].active) {
            _rules[i].active = true;
            _rules[i].fired = false;
            _rules[i].one_shot = one_shot;
            _rules[i].condition = cond;
            _rules[i].action = act;
            strncpy(_rules[i].name, name, sizeof(_rules[i].name) - 1);

            ESP_LOGI(TAG, "Rule #%d added: \"%s\"", i, name);
            return i;
        }
    }
    ESP_LOGW(TAG, "Rule table full (max %d)", MAX_RULES);
    return -1;
}

void SceneEngine::removeRule(int index) {
    if (index >= 0 && index < MAX_RULES) {
        _rules[index].active = false;
        ESP_LOGI(TAG, "Rule #%d removed", index);
    }
}

void SceneEngine::clearRules() {
    memset(_rules, 0, sizeof(_rules));
    ESP_LOGI(TAG, "All rules cleared");
}

uint8_t SceneEngine::getRuleCount() const {
    uint8_t count = 0;
    for (const auto& r : _rules) {
        if (r.active) count++;
    }
    return count;
}

const SceneRule* SceneEngine::getRule(int index) const {
    if (index >= 0 && index < MAX_RULES && _rules[index].active)
        return &_rules[index];
    return nullptr;
}

void SceneEngine::triggerScene(uint8_t index) {
    if (index < MAX_RULES && _rules[index].active) {
        ESP_LOGI(TAG, "▶ Scene %d (\"%s\") triggered manually", index, _rules[index].name);
        executeAction(_rules[index].action);
    } else {
        ESP_LOGW(TAG, "Scene %d not configured — nothing to trigger", index);
    }
}

/* =============================================================================
 * CONDITION EVALUATION
 * ========================================================================== */

bool SceneEngine::checkCondition(const Condition& cond, float temp,
                                   float humidity, bool light_on) {
    DeviceRegistry& reg = DeviceRegistry::instance();

    switch (cond.type) {
        case CondType::TEMP_ABOVE:
            return temp > cond.threshold;

        case CondType::TEMP_BELOW:
            return temp < cond.threshold;

        case CondType::HUMIDITY_ABOVE:
            return humidity > cond.threshold;

        case CondType::HUMIDITY_BELOW:
            return humidity < cond.threshold;

        case CondType::DEVICE_ONLINE: {
            const DeviceEntry* dev = reg.findByRole(cond.target_role);
            return (dev && dev->online);
        }

        case CondType::DEVICE_OFFLINE: {
            const DeviceEntry* dev = reg.findByRole(cond.target_role);
            return (!dev || !dev->online);
        }

        case CondType::STATE_ON:
            /* For LIGHT role, use the passed-in light_on */
            if (cond.target_role == DeviceRole::LIGHT) return light_on;
            return false;

        case CondType::STATE_OFF:
            if (cond.target_role == DeviceRole::LIGHT) return !light_on;
            return false;

        default:
            return false;
    }
}

/* =============================================================================
 * ACTION EXECUTION
 * ========================================================================== */

void SceneEngine::executeAction(const Action& act) {
    DeviceRegistry& reg = DeviceRegistry::instance();
    MessageProtocol& msg = MessageProtocol::instance();

    const DeviceEntry* target = reg.findByRole(act.target_role);
    if (!target || !target->online) {
        ESP_LOGW(TAG, "Action target offline (role=%d)", (int)act.target_role);
        return;
    }

    switch (act.type) {
        case ActType::CMD_ON:
            msg.sendCommand(target->mac, CmdId::ON);
            break;
        case ActType::CMD_OFF:
            msg.sendCommand(target->mac, CmdId::OFF);
            break;
        case ActType::CMD_TOGGLE:
            msg.sendCommand(target->mac, CmdId::TOGGLE);
            break;
        case ActType::CMD_LEVEL: {
            uint8_t level = act.value;
            msg.sendCommand(target->mac, CmdId::SET_LEVEL, &level, 1);
            break;
        }
        case ActType::GARAGE_OPEN:
            msg.sendCommand(target->mac, CmdId::GARAGE_OPEN);
            break;
        case ActType::GARAGE_CLOSE:
            msg.sendCommand(target->mac, CmdId::GARAGE_CLOSE);
            break;
        case ActType::GARAGE_STOP:
            msg.sendCommand(target->mac, CmdId::GARAGE_STOP);
            break;
        default:
            break;
    }
}

/* =============================================================================
 * EVALUATE ALL RULES
 * =============================================================================
 * 
 * For one_shot rules: fires once when condition becomes true,
 * then resets when condition becomes false. This prevents
 * repeated firing (e.g., "temp > 30 → turn on fan" doesn't
 * send ON every 2 seconds while temp stays above 30).
 * ========================================================================== */

void SceneEngine::evaluate(float temp, float humidity, bool light_on) {
    for (auto& rule : _rules) {
        if (!rule.active) continue;

        bool condition_met = checkCondition(rule.condition, temp, humidity, light_on);

        if (condition_met) {
            if (!rule.fired || !rule.one_shot) {
                ESP_LOGI(TAG, "▶ Rule \"%s\" triggered!", rule.name);
                executeAction(rule.action);
                rule.fired = true;
            }
        } else {
            /* Condition no longer met — reset for next trigger */
            if (rule.fired) {
                rule.fired = false;
            }
        }
    }
}
