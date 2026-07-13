/*
 * =============================================================================
 * FILE:        room_registry.cpp
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * =============================================================================
 */

#include "room_registry.h"

static const char* TAG = "RoomReg";

/* NVS key format: "room_N" stores the room struct as a blob */

/* =============================================================================
 * SINGLETON
 * ========================================================================== */

RoomRegistry& RoomRegistry::instance() {
    static RoomRegistry inst;
    return inst;
}

RoomRegistry::RoomRegistry() : _mutex(nullptr) {
    memset(_rooms, 0, sizeof(_rooms));
}

esp_err_t RoomRegistry::begin() {
    // Create mutex for thread safety
    _mutex = xSemaphoreCreateMutex();
    if (_mutex == nullptr) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return ESP_ERR_NO_MEM;
    }
    
    load();
    uint8_t count = getRoomCount();
    ESP_LOGI(TAG, "Room Registry ready: %d rooms loaded", count);
    return ESP_OK;
}

/* =============================================================================
 * ROOM MANAGEMENT
 * ========================================================================== */

int RoomRegistry::createRoom(const char* name) {
    if (_mutex) xSemaphoreTake(_mutex, pdMS_TO_TICKS(100));
    
    int result = -1;
    for (int i = 0; i < MAX_ROOMS; i++) {
        if (!_rooms[i].active) {
            _rooms[i].active = true;
            _rooms[i].device_count = 0;
            memset(_rooms[i].device_macs, 0, sizeof(_rooms[i].device_macs));
            strncpy(_rooms[i].name, name, ROOM_NAME_LEN - 1);
            _rooms[i].name[ROOM_NAME_LEN - 1] = '\0';

            ESP_LOGI(TAG, "Room #%d created: \"%s\"", i, name);
            result = i;
            break;
        }
    }
    
    if (result == -1) {
        ESP_LOGW(TAG, "Room table full (max %d)", MAX_ROOMS);
    }
    
    if (_mutex) xSemaphoreGive(_mutex);
    return result;
}

esp_err_t RoomRegistry::deleteRoom(int room_id) {
    if (!isValidRoom(room_id)) return ESP_ERR_INVALID_ARG;

    if (_mutex) xSemaphoreTake(_mutex, pdMS_TO_TICKS(100));
    
    ESP_LOGI(TAG, "Room #%d deleted: \"%s\" (%d devices unassigned)",
             room_id, _rooms[room_id].name, _rooms[room_id].device_count);

    memset(&_rooms[room_id], 0, sizeof(RoomSlot));
    
    if (_mutex) xSemaphoreGive(_mutex);
    return ESP_OK;
}

esp_err_t RoomRegistry::renameRoom(int room_id, const char* name) {
    if (!isValidRoom(room_id)) return ESP_ERR_INVALID_ARG;

    if (_mutex) xSemaphoreTake(_mutex, pdMS_TO_TICKS(100));
    
    strncpy(_rooms[room_id].name, name, ROOM_NAME_LEN - 1);
    _rooms[room_id].name[ROOM_NAME_LEN - 1] = '\0';
    ESP_LOGI(TAG, "Room #%d renamed: \"%s\"", room_id, name);
    
    if (_mutex) xSemaphoreGive(_mutex);
    return ESP_OK;
}

const char* RoomRegistry::getRoomName(int room_id) const {
    if (!isValidRoom(room_id)) return "Unknown";
    // Note: Returning pointer to internal data - caller should copy if needed
    // Mutex not taken here as name is stable once set
    return _rooms[room_id].name;
}

uint8_t RoomRegistry::getRoomCount() const {
    if (_mutex) xSemaphoreTake(_mutex, pdMS_TO_TICKS(100));
    uint8_t count = 0;
    for (const auto& r : _rooms) {
        if (r.active) count++;
    }
    if (_mutex) xSemaphoreGive(_mutex);
    return count;
}

bool RoomRegistry::isValidRoom(int room_id) const {
    return room_id >= 0 && room_id < MAX_ROOMS && _rooms[room_id].active;
}

const RoomSlot* RoomRegistry::getRoom(int room_id) const {
    if (!isValidRoom(room_id)) return nullptr;
    // Note: Returning pointer to internal data - caller should copy if needed
    return &_rooms[room_id];
}

/* =============================================================================
 * DEVICE ASSIGNMENT
 * ========================================================================== */

esp_err_t RoomRegistry::assignDevice(int room_id, const uint8_t mac[6]) {
    if (!isValidRoom(room_id)) return ESP_ERR_INVALID_ARG;

    if (_mutex) xSemaphoreTake(_mutex, pdMS_TO_TICKS(100));

    /* Remove from current room if already assigned */
    int current_room = getDeviceRoom(mac);
    if (current_room == room_id) {
        if (_mutex) xSemaphoreGive(_mutex);
        return ESP_OK;  /* Already here */
    }
    if (current_room >= 0) {
        // Internal unassign (no mutex since we already hold it)
        int idx = findDeviceInRoom(current_room, mac);
        if (idx >= 0) {
            removeDeviceFromRoom(current_room, idx);
        }
    }

    /* Check capacity */
    RoomSlot& room = _rooms[room_id];
    if (room.device_count >= MAX_DEVICES_PER_ROOM) {
        ESP_LOGW(TAG, "Room \"%s\" full (max %d devices)",
                 room.name, MAX_DEVICES_PER_ROOM);
        if (_mutex) xSemaphoreGive(_mutex);
        return ESP_ERR_NO_MEM;
    }

    /* Add */
    memcpy(room.device_macs[room.device_count], mac, 6);
    room.device_count++;

    ESP_LOGI(TAG, "Device ...%02X:%02X → room \"%s\"",
             mac[4], mac[5], room.name);
    
    if (_mutex) xSemaphoreGive(_mutex);
    return ESP_OK;
}

esp_err_t RoomRegistry::unassignDevice(const uint8_t mac[6]) {
    if (_mutex) xSemaphoreTake(_mutex, pdMS_TO_TICKS(100));
    
    esp_err_t result = ESP_ERR_NOT_FOUND;
    for (int r = 0; r < MAX_ROOMS; r++) {
        if (!_rooms[r].active) continue;
        int idx = findDeviceInRoom(r, mac);
        if (idx >= 0) {
            ESP_LOGI(TAG, "Device ...%02X:%02X removed from \"%s\"",
                     mac[4], mac[5], _rooms[r].name);
            removeDeviceFromRoom(r, idx);
            result = ESP_OK;
            break;
        }
    }
    
    if (_mutex) xSemaphoreGive(_mutex);
    return result;
}

esp_err_t RoomRegistry::moveDevice(const uint8_t mac[6], int new_room_id) {
    return assignDevice(new_room_id, mac);  /* assignDevice handles unassign */
}

int RoomRegistry::getDeviceRoom(const uint8_t mac[6]) const {
    for (int r = 0; r < MAX_ROOMS; r++) {
        if (!_rooms[r].active) continue;
        if (findDeviceInRoom(r, mac) >= 0) return r;
    }
    return ROOM_UNASSIGNED;
}

/* =============================================================================
 * QUERIES
 * ========================================================================== */

uint8_t RoomRegistry::getDevicesInRoom(int room_id, RoomDeviceInfo* out,
                                         uint8_t max_count) const {
    if (!isValidRoom(room_id) || !out) return 0;

    const RoomSlot& room = _rooms[room_id];
    uint8_t count = 0;
    DeviceRegistry& reg = DeviceRegistry::instance();

    for (uint8_t i = 0; i < room.device_count && count < max_count; i++) {
        memcpy(out[count].mac, room.device_macs[i], 6);
        out[count].entry = reg.findByMAC(room.device_macs[i]);
        count++;
    }
    return count;
}

uint8_t RoomRegistry::getDeviceCountInRoom(int room_id) const {
    if (!isValidRoom(room_id)) return 0;
    return _rooms[room_id].device_count;
}

uint8_t RoomRegistry::getDevicesByRoleInRoom(int room_id, DeviceRole role,
                                                RoomDeviceInfo* out,
                                                uint8_t max_count) const {
    if (!isValidRoom(room_id) || !out) return 0;

    const RoomSlot& room = _rooms[room_id];
    DeviceRegistry& reg = DeviceRegistry::instance();
    uint8_t count = 0;

    for (uint8_t i = 0; i < room.device_count && count < max_count; i++) {
        const DeviceEntry* entry = reg.findByMAC(room.device_macs[i]);
        if (entry && entry->role == role) {
            memcpy(out[count].mac, room.device_macs[i], 6);
            out[count].entry = entry;
            count++;
        }
    }
    return count;
}

/* =============================================================================
 * ROOM-WIDE COMMANDS
 * ========================================================================== */

esp_err_t RoomRegistry::sendToRoom(int room_id, CmdId cmd,
                                     const uint8_t* payload, uint8_t len) {
    if (!isValidRoom(room_id)) return ESP_ERR_INVALID_ARG;

    const RoomSlot& room = _rooms[room_id];
    MessageProtocol& msg = MessageProtocol::instance();
    DeviceRegistry& reg = DeviceRegistry::instance();
    uint8_t sent = 0;

    for (uint8_t i = 0; i < room.device_count; i++) {
        const DeviceEntry* entry = reg.findByMAC(room.device_macs[i]);
        if (entry && entry->online) {
            msg.sendCommand(room.device_macs[i], cmd, payload, len);
            sent++;
        }
    }

    ESP_LOGI(TAG, "Sent %s to room \"%s\": %d/%d devices",
             MessageProtocol::cmdName(cmd), room.name,
             sent, room.device_count);
    return ESP_OK;
}

esp_err_t RoomRegistry::sendToRoleInRoom(int room_id, DeviceRole role,
                                           CmdId cmd,
                                           const uint8_t* payload, uint8_t len) {
    if (!isValidRoom(room_id)) return ESP_ERR_INVALID_ARG;

    const RoomSlot& room = _rooms[room_id];
    MessageProtocol& msg = MessageProtocol::instance();
    DeviceRegistry& reg = DeviceRegistry::instance();
    uint8_t sent = 0;

    for (uint8_t i = 0; i < room.device_count; i++) {
        const DeviceEntry* entry = reg.findByMAC(room.device_macs[i]);
        if (entry && entry->online && entry->role == role) {
            msg.sendCommand(room.device_macs[i], cmd, payload, len);
            sent++;
        }
    }

    ESP_LOGI(TAG, "Sent %s to %s devices in \"%s\": %d sent",
             MessageProtocol::cmdName(cmd),
             "role-filtered", room.name, sent);
    return ESP_OK;
}

/* =============================================================================
 * PERSISTENCE
 * =============================================================================
 * 
 * Each room is stored as a blob in NVS:
 *   Key: "room_0", "room_1", ... "room_7"
 *   Value: RoomSlot struct (serialized)
 * 
 * We also store the total count for quick loading:
 *   Key: "room_count"
 * ========================================================================== */

esp_err_t RoomRegistry::save() {
    if (_mutex) xSemaphoreTake(_mutex, pdMS_TO_TICKS(100));
    
    ConfigStore& cfg = ConfigStore::instance();

    for (int i = 0; i < MAX_ROOMS; i++) {
        char key[12];
        snprintf(key, sizeof(key), "room_%d", i);

        if (_rooms[i].active) {
            cfg.setBlob(key, &_rooms[i], sizeof(RoomSlot));
        } else {
            cfg.eraseKey(key);
        }
    }

    ESP_LOGI(TAG, "Saved %d rooms to NVS", getRoomCount());
    
    if (_mutex) xSemaphoreGive(_mutex);
    return ESP_OK;
}

esp_err_t RoomRegistry::load() {
    if (_mutex) xSemaphoreTake(_mutex, pdMS_TO_TICKS(100));
    
    ConfigStore& cfg = ConfigStore::instance();

    for (int i = 0; i < MAX_ROOMS; i++) {
        char key[12];
        snprintf(key, sizeof(key), "room_%d", i);

        size_t len = sizeof(RoomSlot);
        esp_err_t ret = cfg.getBlob(key, &_rooms[i], &len);
        if (ret != ESP_OK || len != sizeof(RoomSlot)) {
            memset(&_rooms[i], 0, sizeof(RoomSlot));
        }
    }

    ESP_LOGI(TAG, "Loaded %d rooms from NVS", getRoomCount());
    
    if (_mutex) xSemaphoreGive(_mutex);
    return ESP_OK;
}

esp_err_t RoomRegistry::clearAll() {
    if (_mutex) xSemaphoreTake(_mutex, pdMS_TO_TICKS(100));
    
    memset(_rooms, 0, sizeof(_rooms));

    ConfigStore& cfg = ConfigStore::instance();
    for (int i = 0; i < MAX_ROOMS; i++) {
        char key[12];
        snprintf(key, sizeof(key), "room_%d", i);
        cfg.eraseKey(key);
    }

    ESP_LOGI(TAG, "All rooms cleared");
    
    if (_mutex) xSemaphoreGive(_mutex);
    return ESP_OK;
}

/* =============================================================================
 * INTERNAL HELPERS
 * ========================================================================== */

int RoomRegistry::findDeviceInRoom(int room_id, const uint8_t mac[6]) const {
    if (!isValidRoom(room_id)) return -1;
    const RoomSlot& room = _rooms[room_id];
    for (uint8_t i = 0; i < room.device_count; i++) {
        if (memcmp(room.device_macs[i], mac, 6) == 0) return i;
    }
    return -1;
}

void RoomRegistry::removeDeviceFromRoom(int room_id, int device_index) {
    RoomSlot& room = _rooms[room_id];
    if (device_index < 0 || device_index >= room.device_count) return;

    /* Shift remaining devices down */
    for (int j = device_index; j < room.device_count - 1; j++) {
        memcpy(room.device_macs[j], room.device_macs[j + 1], 6);
    }
    memset(room.device_macs[room.device_count - 1], 0, 6);
    room.device_count--;
}
