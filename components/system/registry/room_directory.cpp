/*
 * =============================================================================
 * FILE:        room_directory.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — UID-keyed room directory.
 *
 * =============================================================================
 */

#include "room_directory.h"

#include <cstdio>
#include <cstring>

#include "esp_log.h"

#include "config_store.h"

static const char* TAG = "rooms";

namespace {

/** One room as written to NVS. */
struct __attribute__((packed)) PersistedRoom {
    uint16_t uid;
    uint16_t current_mode;
    uint16_t default_mode;
    uint16_t controller_uid;
    char     name[ROOM_NAME_LEN];
};

constexpr const char* KEY_BLOB  = "room_table";
constexpr const char* KEY_COUNT = "room_count";

}  // namespace

RoomDirectory& RoomDirectory::instance() {
    static RoomDirectory inst;
    return inst;
}

esp_err_t RoomDirectory::begin() {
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
    load();
    ESP_LOGI(TAG, "room directory up: %u/%u rooms", _count,
             static_cast<unsigned>(MAX_ROOMS));
    return ESP_OK;
}

/* ─── Slot helpers ───────────────────────────────────────────────────────── */

RoomEntry* RoomDirectory::findMutable(uint16_t room_uid) {
    if (room_uid == UID_NONE || room_uid == UID_BROADCAST) {
        return nullptr;
    }
    for (auto& r : _rooms) {
        if (r.used && r.uid == room_uid) {
            return &r;
        }
    }
    return nullptr;
}

const RoomEntry* RoomDirectory::find(uint16_t room_uid) const {
    return const_cast<RoomDirectory*>(this)->findMutable(room_uid);
}

const RoomEntry* RoomDirectory::findByName(const char* name) const {
    if (name == nullptr) {
        return nullptr;
    }
    for (const auto& r : _rooms) {
        if (r.used && std::strncmp(r.name, name, ROOM_NAME_LEN) == 0) {
            return &r;
        }
    }
    return nullptr;
}

RoomEntry* RoomDirectory::findFreeSlot() {
    for (auto& r : _rooms) {
        if (!r.used) {
            return &r;
        }
    }
    return nullptr;
}

uint16_t RoomDirectory::allocateRoomUid() const {
    /*
     * Rooms draw from the same UID space as devices so a room controller can
     * be addressed as a device and its room without the two colliding.
     */
    const DeviceDirectory& devices = DeviceDirectory::instance();
    for (uint32_t candidate = UID_DEVICE_FIRST; candidate <= UID_MAX; candidate++) {
        const uint16_t uid = static_cast<uint16_t>(candidate);
        if (find(uid) == nullptr && !devices.contains(uid)) {
            return uid;
        }
    }
    return UID_NONE;
}

/* ─── Rooms ──────────────────────────────────────────────────────────────── */

uint16_t RoomDirectory::create(const char* name) {
    const uint16_t uid = allocateRoomUid();
    if (uid == UID_NONE) {
        ESP_LOGE(TAG, "no free room UID");
        return UID_NONE;
    }
    if (createWithUid(uid, name) != ESP_OK) {
        return UID_NONE;
    }
    return uid;
}

esp_err_t RoomDirectory::createWithUid(uint16_t room_uid, const char* name) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (room_uid == UID_NONE || room_uid == UID_BROADCAST) {
        return ESP_ERR_INVALID_ARG;
    }
    if (find(room_uid) != nullptr) {
        ESP_LOGW(TAG, "room 0x%04X already exists", room_uid);
        return ESP_ERR_INVALID_STATE;
    }

    RoomEntry* room = findFreeSlot();
    if (room == nullptr) {
        ESP_LOGE(TAG, "room table full (%u)", static_cast<unsigned>(MAX_ROOMS));
        return ESP_ERR_NO_MEM;
    }

    *room = RoomEntry{};
    room->uid  = room_uid;
    room->used = true;
    if (name != nullptr && name[0] != '\0') {
        std::strncpy(room->name, name, ROOM_NAME_LEN - 1);
    } else {
        std::snprintf(room->name, ROOM_NAME_LEN, "Room-%04X", room_uid);
    }
    room->name[ROOM_NAME_LEN - 1] = '\0';
    _count++;

    save();
    ESP_LOGI(TAG, "created room '%s' uid=0x%04X", room->name, room_uid);
    return ESP_OK;
}

esp_err_t RoomDirectory::remove(uint16_t room_uid) {
    RoomEntry* room = findMutable(room_uid);
    if (room == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }

    /*
     * Detach the members rather than deleting them. Losing a room should
     * never cost the user their pairings — the devices simply become
     * unassigned and can be dropped into another room.
     */
    DeviceDirectory& devices = DeviceDirectory::instance();
    uint16_t orphans[MAX_DEVICES_PER_ROOM];
    uint16_t n = 0;
    devices.forEachInRoom(room_uid, [&](const DeviceEntry& d) {
        if (n < MAX_DEVICES_PER_ROOM) {
            orphans[n++] = d.uid;
        }
        return true;
    });
    for (uint16_t i = 0; i < n; i++) {
        devices.setRoom(orphans[i], UID_NONE);
    }

    ESP_LOGI(TAG, "deleted room '%s' (0x%04X), %u devices unassigned",
             room->name, room_uid, n);
    *room = RoomEntry{};
    _count--;
    save();
    return ESP_OK;
}

esp_err_t RoomDirectory::rename(uint16_t room_uid, const char* name) {
    RoomEntry* room = findMutable(room_uid);
    if (room == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    if (name == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    std::strncpy(room->name, name, ROOM_NAME_LEN - 1);
    room->name[ROOM_NAME_LEN - 1] = '\0';
    save();
    return ESP_OK;
}

esp_err_t RoomDirectory::setCurrentMode(uint16_t room_uid, uint16_t mode_id) {
    RoomEntry* room = findMutable(room_uid);
    if (room == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    room->current_mode = mode_id;
    save();
    return ESP_OK;
}

esp_err_t RoomDirectory::setDefaultMode(uint16_t room_uid, uint16_t mode_id) {
    RoomEntry* room = findMutable(room_uid);
    if (room == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    room->default_mode = mode_id;
    save();
    return ESP_OK;
}

esp_err_t RoomDirectory::setController(uint16_t room_uid, uint16_t controller_uid) {
    RoomEntry* room = findMutable(room_uid);
    if (room == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    room->controller_uid = controller_uid;
    save();
    ESP_LOGI(TAG, "room '%s' now controlled by 0x%04X", room->name, controller_uid);
    return ESP_OK;
}

/* ─── Iteration ──────────────────────────────────────────────────────────── */

void RoomDirectory::forEach(const std::function<bool(const RoomEntry&)>& fn) const {
    if (!fn) {
        return;
    }
    for (const auto& r : _rooms) {
        if (r.used && !fn(r)) {
            return;
        }
    }
}

void RoomDirectory::forEachDevice(
        uint16_t room_uid, const std::function<bool(const DeviceEntry&)>& fn) const {
    DeviceDirectory::instance().forEachInRoom(room_uid, fn);
}

uint16_t RoomDirectory::deviceCount(uint16_t room_uid) const {
    uint16_t n = 0;
    DeviceDirectory::instance().forEachInRoom(room_uid, [&n](const DeviceEntry&) {
        n++;
        return true;
    });
    return n;
}

/* ─── Persistence ────────────────────────────────────────────────────────── */

esp_err_t RoomDirectory::save() const {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    static PersistedRoom table[MAX_ROOMS];
    uint16_t n = 0;
    for (const auto& r : _rooms) {
        if (!r.used || n >= MAX_ROOMS) {
            continue;
        }
        PersistedRoom& p = table[n++];
        p.uid            = r.uid;
        p.current_mode   = r.current_mode;
        p.default_mode   = r.default_mode;
        p.controller_uid = r.controller_uid;
        std::memcpy(p.name, r.name, ROOM_NAME_LEN);
    }

    ConfigStore& cfg = ConfigStore::instance();
    const esp_err_t err = cfg.setBlob(KEY_BLOB, table, sizeof(PersistedRoom) * n);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "save failed: %s", esp_err_to_name(err));
        return err;
    }
    cfg.setU16(KEY_COUNT, n);
    cfg.commit();
    return ESP_OK;
}

esp_err_t RoomDirectory::load() {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    ConfigStore& cfg = ConfigStore::instance();
    const uint16_t n = cfg.getU16(KEY_COUNT, 0, 0, MAX_ROOMS);
    if (n == 0) {
        return ESP_OK;
    }

    static PersistedRoom table[MAX_ROOMS];
    size_t len = sizeof(PersistedRoom) * n;
    if (cfg.getBlob(KEY_BLOB, table, &len) != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    const uint16_t usable = static_cast<uint16_t>(len / sizeof(PersistedRoom));

    for (auto& r : _rooms) {
        r = RoomEntry{};
    }
    _count = 0;

    for (uint16_t i = 0; i < usable && i < MAX_ROOMS; i++) {
        const PersistedRoom& p = table[i];
        if (p.uid == UID_NONE || p.uid == UID_BROADCAST) {
            continue;
        }
        RoomEntry& r = _rooms[_count++];
        r.uid            = p.uid;
        r.current_mode   = p.current_mode;
        r.default_mode   = p.default_mode;
        r.controller_uid = p.controller_uid;
        std::memcpy(r.name, p.name, ROOM_NAME_LEN);
        r.name[ROOM_NAME_LEN - 1] = '\0';
        r.used = true;
    }

    ESP_LOGI(TAG, "loaded %u rooms", _count);
    return ESP_OK;
}

esp_err_t RoomDirectory::clear() {
    for (auto& r : _rooms) {
        r = RoomEntry{};
    }
    _count = 0;
    if (_ready) {
        ConfigStore::instance().eraseKey(KEY_BLOB);
        ConfigStore::instance().setU16(KEY_COUNT, 0);
        ConfigStore::instance().commit();
    }
    return ESP_OK;
}
