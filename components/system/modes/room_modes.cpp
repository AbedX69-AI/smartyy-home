/*
 * =============================================================================
 * FILE:        room_modes.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — room modes, overrides and snap-back.
 *
 * =============================================================================
 */

#include "room_modes.h"

#include <cstdio>
#include <cstring>

#include "esp_log.h"
#include "esp_timer.h"

#include "config_store.h"

static const char* TAG = "modes";

/* ═══════════════════════════════════════════════════════════════════════════
 * State -> command translation
 * ═══════════════════════════════════════════════════════════════════════════ */

bool modeTypeIsControllable(DeviceType type) {
    switch (type) {
        case DeviceType::LIGHT:
        case DeviceType::SWITCH:
        case DeviceType::OUTLET:
        case DeviceType::THERMOSTAT:
        case DeviceType::GARAGE_DOOR:
        case DeviceType::LOCK:
        case DeviceType::BLINDS:
        case DeviceType::FAN:
        case DeviceType::HEATER:
        case DeviceType::HUMIDIFIER:
            return true;

        /* A sensor reports; it has nothing a mode could set. Including one in
         * a mode would store a target that can never be commanded. */
        case DeviceType::SENSOR:
        case DeviceType::CAMERA:
        /* A doorbell reports and is answered; there is no target state a mode
         * could restore it to. Muting the chime is a setting, not a scene. */
        case DeviceType::DOORBELL:
        case DeviceType::SPEAKER:
        case DeviceType::ROOM_CONTROLLER:
        case DeviceType::MAIN_CONTROLLER:
        case DeviceType::UNKNOWN:
            return false;
    }
    return false;
}

bool modeStateToCommand(DeviceType type, const uint8_t* status, uint8_t len, ModeDeviceState& out) {
    if (status == nullptr || !modeTypeIsControllable(type)) {
        return false;
    }

    ModeDeviceState s{};
    s.device_type = static_cast<uint8_t>(type);

    switch (type) {
        case DeviceType::LIGHT: {
            /* STATE_RESPONSE: [on, brightness, r, g, b, colour_temp] */
            if (len < 2) {
                return false;
            }
            if (status[0] == 0) {
                /* Off is off. Recording "set brightness 80" for a light that
                 * is off would turn it on when the mode was applied. */
                s.function_code = static_cast<uint8_t>(FnLight::OFF);
                s.param_len     = 0;
            } else if (len >= 5) {
                s.function_code = static_cast<uint8_t>(FnLight::SET_LEVEL_RGB);
                s.params[0]     = status[1]; /* brightness */
                s.params[1]     = status[2]; /* r */
                s.params[2]     = status[3]; /* g */
                s.params[3]     = status[4]; /* b */
                s.param_len     = 4;
            } else {
                s.function_code = static_cast<uint8_t>(FnLight::SET_BRIGHTNESS);
                s.params[0]     = status[1];
                s.param_len     = 1;
            }
            break;
        }

        case DeviceType::SWITCH: {
            if (len < 1)
                return false;
            s.function_code = static_cast<uint8_t>(status[0] ? FnSwitch::ON : FnSwitch::OFF);
            s.param_len     = 0;
            break;
        }

        case DeviceType::OUTLET: {
            if (len < 1)
                return false;
            s.function_code = static_cast<uint8_t>(status[0] ? FnOutlet::ON : FnOutlet::OFF);
            s.param_len     = 0;
            break;
        }

        case DeviceType::LOCK: {
            if (len < 1)
                return false;
            s.function_code = static_cast<uint8_t>(status[0] ? FnLock::LOCK : FnLock::UNLOCK);
            s.param_len     = 0;
            break;
        }

        case DeviceType::BLINDS: {
            /* STATE_RESPONSE: [position 0-100] */
            if (len < 1)
                return false;
            s.function_code = static_cast<uint8_t>(FnBlinds::SET_POSITION);
            s.params[0]     = status[0];
            s.param_len     = 1;
            break;
        }

        case DeviceType::GARAGE_DOOR: {
            /* STATE_RESPONSE: [position 0-100, is_moving].
             * Only fully open and fully closed are meaningful mode targets —
             * "half open" is not a state a door can be commanded into. */
            if (len < 1)
                return false;
            s.function_code =
                    static_cast<uint8_t>(status[0] >= 50 ? FnGarage::OPEN : FnGarage::CLOSE);
            s.param_len = 0;
            break;
        }

        case DeviceType::FAN:
        case DeviceType::HEATER:
        case DeviceType::HUMIDIFIER: {
            /* STATE_RESPONSE: [on, speed] */
            if (len < 1)
                return false;
            if (status[0] == 0 || len < 2) {
                s.function_code = static_cast<uint8_t>(status[0] ? FnFan::ON : FnFan::OFF);
                s.param_len     = 0;
            } else {
                s.function_code = static_cast<uint8_t>(FnFan::SET_SPEED);
                s.params[0]     = status[1];
                s.param_len     = 1;
            }
            break;
        }

        case DeviceType::THERMOSTAT: {
            /* STATE_RESPONSE: [setpoint f32, current f32, mode].
             * Only the setpoint is captured: the current temperature is a
             * reading, not a target, and the operating mode is a second
             * command that would not fit alongside it. */
            if (len < 4)
                return false;
            s.function_code = static_cast<uint8_t>(FnThermostat::SET_SETPOINT);
            std::memcpy(s.params, status, 4);
            s.param_len = 4;
            break;
        }

        default:
            return false;
    }

    out = s;
    return true;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Engine
 * ═══════════════════════════════════════════════════════════════════════════ */

ModeEngine& ModeEngine::instance() {
    static ModeEngine inst;
    return inst;
}

esp_err_t ModeEngine::begin() {
    if (_ready) {
        return ESP_OK;
    }
    ConfigStore& cfg = ConfigStore::instance();
    if (!cfg.isOpen()) {
        const esp_err_t err = cfg.begin();
        if (err != ESP_OK) {
            return err;
        }
    }
    _ready = true;
    ESP_LOGI(TAG, "mode engine up (%u modes/room, %u overrides)",
             static_cast<unsigned>(MAX_MODES_PER_ROOM),
             static_cast<unsigned>(MAX_DEVICE_OVERRIDES));
    return ESP_OK;
}

/* ─── State cache ────────────────────────────────────────────────────────── */

CachedState* ModeEngine::cacheSlot(uint16_t uid) {
    CachedState* free_slot = nullptr;
    for (auto& c : _cache) {
        if (c.used && c.uid == uid) {
            return &c;
        }
        if (!c.used && free_slot == nullptr) {
            free_slot = &c;
        }
    }
    return free_slot;
}

void ModeEngine::observeState(uint16_t uid, DeviceType type, const uint8_t* status, uint8_t len) {
    if (!uidIsAssignable(uid) || status == nullptr || len == 0) {
        return;
    }
    CachedState* c = cacheSlot(uid);
    if (c == nullptr) {
        return; /* cache is sized to MAX_DEVICES; this should not happen */
    }
    c->uid         = uid;
    c->device_type = static_cast<uint8_t>(type);
    c->len         = (len < PROTO_PARAM_MAX) ? len : PROTO_PARAM_MAX;
    c->at_ms       = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    c->used        = true;
    std::memcpy(c->data, status, c->len);
}

const CachedState* ModeEngine::cachedState(uint16_t uid) const {
    for (const auto& c : _cache) {
        if (c.used && c.uid == uid) {
            return &c;
        }
    }
    return nullptr;
}

int64_t ModeEngine::stateAgeMs(uint16_t uid) const {
    const CachedState* c = cachedState(uid);
    if (c == nullptr) {
        return -1;
    }
    /* Unsigned subtraction, so this stays correct across the uint32 wrap. */
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    return static_cast<int64_t>(now_ms - c->at_ms);
}

/* ─── Persistence ────────────────────────────────────────────────────────── */

void ModeEngine::modeKey(uint16_t room_uid, uint16_t mode_id, char* out, size_t out_len) const {
    /* NVS keys cap at 15 characters. "m0142_0001" is 10. */
    std::snprintf(out, out_len, "m%04X_%04X", room_uid, mode_id);
}

/** One mode as written to NVS. Fixed size keeps the blob read trivial. */
struct __attribute__((packed)) PersistedMode {
    uint16_t mode_id;
    uint16_t room_uid;
    char name[MODE_NAME_LEN];
    uint8_t state_count;
    ModeDeviceState states[MAX_DEVICES_PER_ROOM];
};

bool ModeEngine::loadMode(uint16_t room_uid, uint16_t mode_id, RoomMode& out) const {
    if (!_ready) {
        return false;
    }
    char key[16];
    modeKey(room_uid, mode_id, key, sizeof(key));

    static PersistedMode buf;
    size_t len = sizeof(buf);
    if (ConfigStore::instance().getBlob(key, &buf, &len) != ESP_OK) {
        return false;
    }
    if (len < sizeof(PersistedMode) - sizeof(buf.states)) {
        return false; /* truncated header */
    }

    out.mode_id  = buf.mode_id;
    out.room_uid = buf.room_uid;
    std::memcpy(out.name, buf.name, MODE_NAME_LEN);
    out.name[MODE_NAME_LEN - 1] = '\0';
    out.state_count =
            (buf.state_count <= MAX_DEVICES_PER_ROOM) ? buf.state_count : MAX_DEVICES_PER_ROOM;
    std::memcpy(out.states, buf.states, sizeof(ModeDeviceState) * out.state_count);
    return true;
}

esp_err_t ModeEngine::saveMode(const RoomMode& mode) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (mode.state_count > MAX_DEVICES_PER_ROOM) {
        return ESP_ERR_INVALID_SIZE;
    }

    char key[16];
    modeKey(mode.room_uid, mode.mode_id, key, sizeof(key));

    static PersistedMode buf;
    std::memset(&buf, 0, sizeof(buf));
    buf.mode_id     = mode.mode_id;
    buf.room_uid    = mode.room_uid;
    buf.state_count = mode.state_count;
    std::memcpy(buf.name, mode.name, MODE_NAME_LEN);
    std::memcpy(buf.states, mode.states, sizeof(ModeDeviceState) * mode.state_count);

    ConfigStore& cfg    = ConfigStore::instance();
    const esp_err_t err = cfg.setBlob(key, &buf, sizeof(buf));
    if (err == ESP_OK) {
        cfg.commit();
    }
    return err;
}

bool ModeEngine::hasMode(uint16_t room_uid, uint16_t mode_id) const {
    RoomMode tmp;
    return loadMode(room_uid, mode_id, tmp);
}

esp_err_t ModeEngine::deleteMode(uint16_t room_uid, uint16_t mode_id) {
    char key[16];
    modeKey(room_uid, mode_id, key, sizeof(key));
    const esp_err_t err = ConfigStore::instance().eraseKey(key);
    ConfigStore::instance().commit();
    return err;
}

uint16_t ModeEngine::allocateModeId(uint16_t room_uid) const {
    for (uint16_t id = MODE_ID_CUSTOM_FIRST; id < MODE_ID_CUSTOM_FIRST + MAX_MODES_PER_ROOM; id++) {
        if (!hasMode(room_uid, id)) {
            return id;
        }
    }
    return 0;
}

/* ─── Recording ──────────────────────────────────────────────────────────── */

esp_err_t ModeEngine::recordMode(uint16_t room_uid, uint16_t mode_id, const char* name,
                                 uint16_t* out_id) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!RoomDirectory::instance().contains(room_uid)) {
        return ESP_ERR_NOT_FOUND;
    }

    uint16_t id = mode_id;
    if (id == 0) {
        id = allocateModeId(room_uid);
        if (id == 0) {
            ESP_LOGE(TAG, "room 0x%04X has no free mode slot", room_uid);
            return ESP_ERR_NO_MEM;
        }
    }

    RoomMode mode;
    mode.mode_id  = id;
    mode.room_uid = room_uid;
    std::snprintf(mode.name, MODE_NAME_LEN, "%s", name ? name : "Mode");
    mode.state_count = 0;

    bool overflow = false;
    DeviceDirectory::instance().forEachInRoom(room_uid, [&](const DeviceEntry& d) {
        if (!modeTypeIsControllable(d.type)) {
            return true; /* sensors have nothing to set */
        }
        const CachedState* c = cachedState(d.uid);
        if (c == nullptr) {
            /* Never reported. Skipping is better than guessing: a mode
                 * containing an invented target would command a device into a
                 * state nobody chose. */
            ESP_LOGD(TAG, "0x%04X has no cached state, not recorded", d.uid);
            return true;
        }
        if (mode.state_count >= MAX_DEVICES_PER_ROOM) {
            overflow = true;
            return false;
        }
        ModeDeviceState s;
        if (!modeStateToCommand(static_cast<DeviceType>(c->device_type), c->data, c->len, s)) {
            return true;
        }
        s.uid                           = d.uid;
        mode.states[mode.state_count++] = s;
        return true;
    });

    if (overflow) {
        return ESP_ERR_INVALID_SIZE;
    }

    const esp_err_t err = saveMode(mode);
    if (err != ESP_OK) {
        return err;
    }
    if (out_id != nullptr) {
        *out_id = id;
    }
    ESP_LOGI(TAG, "recorded '%s' (0x%04X) for room 0x%04X: %u devices", mode.name, id, room_uid,
             mode.state_count);
    return ESP_OK;
}

esp_err_t ModeEngine::seedBuiltIns(uint16_t room_uid) {
    if (!RoomDirectory::instance().contains(room_uid)) {
        return ESP_ERR_NOT_FOUND;
    }

    /*
     * Outside and Sleep are built from per-type defaults rather than from the
     * current room state — the point of "Outside" is that everything is off,
     * whatever it happened to be when the room was created.
     */
    struct Preset {
        uint16_t id;
        const char* name;
        bool lights_on;
        uint8_t brightness;
        bool locked;
    };
    const Preset presets[] = {
            {MODE_ID_OUTSIDE, "Outside", false, 0, true},
            {MODE_ID_SLEEP, "Sleep", true, 10, true},
    };

    for (const auto& p : presets) {
        if (hasMode(room_uid, p.id)) {
            continue; /* never clobber a mode the user has adjusted */
        }

        RoomMode mode;
        mode.mode_id  = p.id;
        mode.room_uid = room_uid;
        std::snprintf(mode.name, MODE_NAME_LEN, "%s", p.name);
        mode.state_count = 0;

        DeviceDirectory::instance().forEachInRoom(room_uid, [&](const DeviceEntry& d) {
            if (mode.state_count >= MAX_DEVICES_PER_ROOM) {
                return false;
            }
            ModeDeviceState s{};
            s.uid         = d.uid;
            s.device_type = static_cast<uint8_t>(d.type);

            switch (d.type) {
                case DeviceType::LIGHT:
                    if (p.lights_on) {
                        s.function_code = static_cast<uint8_t>(FnLight::SET_BRIGHTNESS);
                        s.params[0]     = p.brightness;
                        s.param_len     = 1;
                    } else {
                        s.function_code = static_cast<uint8_t>(FnLight::OFF);
                        s.param_len     = 0;
                    }
                    break;
                case DeviceType::LOCK:
                    s.function_code =
                            static_cast<uint8_t>(p.locked ? FnLock::LOCK : FnLock::UNLOCK);
                    s.param_len = 0;
                    break;
                case DeviceType::SWITCH:
                    s.function_code = static_cast<uint8_t>(FnSwitch::OFF);
                    s.param_len     = 0;
                    break;
                case DeviceType::OUTLET:
                    s.function_code = static_cast<uint8_t>(FnOutlet::OFF);
                    s.param_len     = 0;
                    break;
                case DeviceType::FAN:
                case DeviceType::HEATER:
                case DeviceType::HUMIDIFIER:
                    s.function_code = static_cast<uint8_t>(FnFan::OFF);
                    s.param_len     = 0;
                    break;
                default:
                    return true; /* nothing sensible to preset */
            }
            mode.states[mode.state_count++] = s;
            return true;
        });

        saveMode(mode);
        ESP_LOGI(TAG, "seeded '%s' for room 0x%04X (%u devices)", mode.name, room_uid,
                 mode.state_count);
    }

    /* "Home" is whatever the room looks like now — it is the baseline the
     * user is presumably sitting in when they set the room up. */
    if (!hasMode(room_uid, MODE_ID_HOME)) {
        recordMode(room_uid, MODE_ID_HOME, "Home");
    }
    return ESP_OK;
}

/* ─── Applying ───────────────────────────────────────────────────────────── */

esp_err_t ModeEngine::applyMode(uint16_t room_uid, uint16_t mode_id, uint8_t* out_commanded) {
    RoomMode mode;
    if (!loadMode(room_uid, mode_id, mode)) {
        ESP_LOGW(TAG, "room 0x%04X has no mode 0x%04X", room_uid, mode_id);
        return ESP_ERR_NOT_FOUND;
    }

    /* Applying a mode is the definitive statement of what the room should be,
     * so every "the user changed this" note for the room is void. */
    clearOverrides(room_uid);

    DeviceDirectory& dir = DeviceDirectory::instance();
    Protocol& proto      = Protocol::instance();
    uint8_t commanded    = 0;

    for (uint8_t i = 0; i < mode.state_count; i++) {
        const ModeDeviceState& s = mode.states[i];

        const DeviceEntry* e = dir.find(s.uid);
        if (e == nullptr) {
            /* Device was removed since the mode was recorded. */
            continue;
        }
        if (!e->isOnline()) {
            /* Skip rather than block: send() would spend up to 15 s walking
             * the fallback chain for a device that is known to be down, and
             * one dead light must not stop the rest of the room. */
            ESP_LOGD(TAG, "0x%04X offline, skipped", s.uid);
            continue;
        }

        const esp_err_t rc = proto.send(s.uid, static_cast<DeviceType>(s.device_type),
                                        s.function_code, s.params, s.param_len);
        if (rc == ESP_OK) {
            commanded++;
        } else {
            ESP_LOGW(TAG, "0x%04X did not accept the mode: %s", s.uid, esp_err_to_name(rc));
        }
    }

    RoomDirectory::instance().setCurrentMode(room_uid, mode_id);

    if (out_commanded != nullptr) {
        *out_commanded = commanded;
    }
    ESP_LOGI(TAG, "applied '%s' to room 0x%04X: %u/%u devices", mode.name, room_uid, commanded,
             mode.state_count);
    if (_on_applied) {
        _on_applied(room_uid, mode_id, commanded);
    }
    return ESP_OK;
}

esp_err_t ModeEngine::snapBack(uint16_t room_uid, uint8_t* out_commanded) {
    const RoomEntry* room = RoomDirectory::instance().find(room_uid);
    if (room == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    if (room->current_mode == MODE_NONE) {
        /* No mode is active, so there is nothing to snap back to. */
        return ESP_ERR_INVALID_STATE;
    }
    return applyMode(room_uid, room->current_mode, out_commanded);
}

/* ─── Overrides ──────────────────────────────────────────────────────────── */

ModeOverride* ModeEngine::findOverride(uint16_t uid) {
    for (auto& o : _overrides) {
        if (o.used && o.uid == uid) {
            return &o;
        }
    }
    return nullptr;
}

ModeOverride* ModeEngine::overrideSlot(uint16_t uid) {
    ModeOverride* existing = findOverride(uid);
    if (existing != nullptr) {
        return existing;
    }
    for (auto& o : _overrides) {
        if (!o.used) {
            return &o;
        }
    }
    return nullptr;
}

void ModeEngine::noteUserCommand(uint16_t uid, uint8_t function_code, const uint8_t* params,
                                 uint8_t len) {
    if (!uidIsAssignable(uid) || len > 6) {
        return;
    }

    const DeviceEntry* e = DeviceDirectory::instance().find(uid);
    if (e == nullptr || !uidIsAssignable(e->room_uid)) {
        /* Not in a room, so no mode can apply to it. */
        return;
    }

    const RoomEntry* room = RoomDirectory::instance().find(e->room_uid);
    if (room == nullptr || room->current_mode == MODE_NONE) {
        return; /* no active mode to drift from */
    }

    /*
     * If the command matches what the mode already wants, this is not a drift
     * — the user has manually returned the device to its mode target. Clearing
     * rather than recording keeps "3 devices differ from Sleep" honest.
     */
    RoomMode mode;
    if (loadMode(e->room_uid, room->current_mode, mode)) {
        for (uint8_t i = 0; i < mode.state_count; i++) {
            const ModeDeviceState& s = mode.states[i];
            if (s.uid != uid) {
                continue;
            }
            const bool same = s.function_code == function_code && s.param_len == len &&
                              (len == 0 || std::memcmp(s.params, params, len) == 0);
            if (same) {
                ModeOverride* o = findOverride(uid);
                if (o != nullptr) {
                    *o = ModeOverride{};
                    ESP_LOGD(TAG, "0x%04X back on target", uid);
                    if (_on_override) {
                        _on_override(e->room_uid, uid, false);
                    }
                }
                return;
            }
            break;
        }
    }

    ModeOverride* o = overrideSlot(uid);
    if (o == nullptr) {
        ESP_LOGW(TAG, "override table full (%u)", static_cast<unsigned>(MAX_DEVICE_OVERRIDES));
        return;
    }

    const bool is_new = !o->used;
    o->uid            = uid;
    o->room_uid       = e->room_uid;
    o->function_code  = function_code;
    o->param_len      = len;
    o->since_ms       = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    o->used           = true;
    std::memset(o->params, 0, sizeof(o->params));
    if (params != nullptr && len > 0) {
        std::memcpy(o->params, params, len);
    }

    if (is_new) {
        ESP_LOGD(TAG, "0x%04X overridden away from mode", uid);
        if (_on_override) {
            _on_override(e->room_uid, uid, true);
        }
    }
}

bool ModeEngine::isOverridden(uint16_t uid) const {
    return const_cast<ModeEngine*>(this)->findOverride(uid) != nullptr;
}

uint16_t ModeEngine::overrideCount(uint16_t room_uid) const {
    uint16_t n = 0;
    for (const auto& o : _overrides) {
        if (o.used && o.room_uid == room_uid) {
            n++;
        }
    }
    return n;
}

void ModeEngine::clearOverrides(uint16_t room_uid) {
    for (auto& o : _overrides) {
        if (o.used && o.room_uid == room_uid) {
            const uint16_t uid = o.uid;
            o                  = ModeOverride{};
            if (_on_override) {
                _on_override(room_uid, uid, false);
            }
        }
    }
}

void ModeEngine::forEachOverride(const std::function<bool(const ModeOverride&)>& fn) const {
    if (!fn) {
        return;
    }
    for (const auto& o : _overrides) {
        if (o.used && !fn(o)) {
            return;
        }
    }
}
