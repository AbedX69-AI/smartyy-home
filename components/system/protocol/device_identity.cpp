/*
 * =============================================================================
 * FILE:        device_identity.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — persistent device identity, backed by ConfigStore/NVS.
 *
 * =============================================================================
 */

#include "device_identity.h"

#include <cstdio>
#include <cstring>

#include "esp_log.h"

#include "config_store.h"

static const char* TAG = "identity";

/*
 * NVS keys. Kept at or under 15 characters — the ESP-IDF limit — and
 * deliberately short, since every one costs flash in the key table.
 */
namespace {
constexpr const char* KEY_UID       = "dev_uid";
constexpr const char* KEY_TYPE      = "dev_type";
constexpr const char* KEY_NAME      = "dev_name";
constexpr const char* KEY_ROOM_UID  = "room_uid";
constexpr const char* KEY_MAIN_UID  = "main_uid";
constexpr const char* KEY_TRANSPORT = "def_tport";
}  // namespace

DeviceIdentity& DeviceIdentity::instance() {
    static DeviceIdentity inst;
    return inst;
}

esp_err_t DeviceIdentity::begin(DeviceType type, uint16_t fw_version,
                                uint8_t hw_revision) {
    ConfigStore& cfg = ConfigStore::instance();
    if (!cfg.isOpen()) {
        const esp_err_t err = cfg.begin();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "config store unavailable: %s", esp_err_to_name(err));
            return err;
        }
    }

    /*
     * Type and version come from the firmware image, not from NVS: re-flashing
     * a board as a different device type must take effect immediately. The
     * stored copy exists only so a controller reading NVS directly (recovery
     * tooling) sees something sensible.
     */
    _type        = type;
    _fw_version  = fw_version;
    _hw_revision = hw_revision;
    cfg.setU8(KEY_TYPE, static_cast<uint8_t>(type));

    _uid      = cfg.getU16(KEY_UID, UID_BROADCAST);
    _room_uid = cfg.getU16(KEY_ROOM_UID, UID_NONE);
    _main_uid = cfg.getU16(KEY_MAIN_UID, UID_NONE);

    /* Bounds-checked read: a corrupt NVS byte here would index a transport
     * array out of range, so clamp it at the store rather than downstream. */
    _default_transport = static_cast<Transport>(
        cfg.getU8(KEY_TRANSPORT,
                  static_cast<uint8_t>(Transport::ESPNOW),
                  0,
                  static_cast<uint8_t>(Transport::COUNT) - 1));

    if (cfg.getString(KEY_NAME, _name, sizeof(_name)) != ESP_OK || _name[0] == '\0') {
        /* No name yet: fall back to "<TYPE>-<uid>" so logs stay readable. */
        std::snprintf(_name, sizeof(_name), "%s-%04X", deviceTypeName(type), _uid);
    }

    _ready = true;

    if (isPaired()) {
        ESP_LOGI(TAG, "%s '%s' uid=0x%04X room=0x%04X main=0x%04X fw=%u.%u",
                 deviceTypeName(_type), _name, _uid, _room_uid, _main_uid,
                 static_cast<unsigned>(_fw_version >> 8),
                 static_cast<unsigned>(_fw_version & 0xFF));
    } else {
        ESP_LOGW(TAG, "%s is UNPAIRED - will announce until a controller "
                      "assigns a UID", deviceTypeName(_type));
    }
    return ESP_OK;
}

esp_err_t DeviceIdentity::setUid(uint16_t uid) {
    if (!uidIsAssignable(uid)) {
        ESP_LOGE(TAG, "refusing reserved uid 0x%04X", uid);
        return ESP_ERR_INVALID_ARG;
    }
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    _uid = uid;
    const esp_err_t err = ConfigStore::instance().setU16(KEY_UID, uid);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "uid write failed: %s", esp_err_to_name(err));
        return err;
    }
    ConfigStore::instance().commit();
    ESP_LOGI(TAG, "uid assigned: 0x%04X", uid);
    return ESP_OK;
}

esp_err_t DeviceIdentity::setRoomUid(uint16_t room_uid) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    _room_uid = room_uid;
    const esp_err_t err = ConfigStore::instance().setU16(KEY_ROOM_UID, room_uid);
    ConfigStore::instance().commit();
    return err;
}

esp_err_t DeviceIdentity::setMainUid(uint16_t main_uid) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    _main_uid = main_uid;
    const esp_err_t err = ConfigStore::instance().setU16(KEY_MAIN_UID, main_uid);
    ConfigStore::instance().commit();
    return err;
}

esp_err_t DeviceIdentity::setName(const char* name) {
    if (name == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    std::strncpy(_name, name, sizeof(_name) - 1);
    _name[sizeof(_name) - 1] = '\0';

    const esp_err_t err = ConfigStore::instance().setString(KEY_NAME, _name);
    ConfigStore::instance().commit();
    ESP_LOGI(TAG, "renamed to '%s'", _name);
    return err;
}

esp_err_t DeviceIdentity::setDefaultTransport(Transport t) {
    if (t >= Transport::COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (t == _default_transport) {
        return ESP_OK;  /* Avoid a needless flash write on every send. */
    }

    _default_transport = t;
    const esp_err_t err = ConfigStore::instance().setU8(KEY_TRANSPORT,
                                                        static_cast<uint8_t>(t));
    ConfigStore::instance().commit();
    ESP_LOGD(TAG, "default transport now %s", transportName(t));
    return err;
}

esp_err_t DeviceIdentity::factoryReset() {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    ConfigStore& cfg = ConfigStore::instance();
    cfg.eraseKey(KEY_UID);
    cfg.eraseKey(KEY_NAME);
    cfg.eraseKey(KEY_ROOM_UID);
    cfg.eraseKey(KEY_MAIN_UID);
    cfg.eraseKey(KEY_TRANSPORT);
    cfg.commit();

    _uid               = UID_BROADCAST;
    _room_uid          = UID_NONE;
    _main_uid          = UID_NONE;
    _default_transport = Transport::ESPNOW;
    std::snprintf(_name, sizeof(_name), "%s-%04X", deviceTypeName(_type), _uid);

    ESP_LOGW(TAG, "factory reset - device is unpaired");
    return ESP_OK;
}
