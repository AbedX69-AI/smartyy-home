/*
 * =============================================================================
 * FILE:        room_registry.h
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x)
 * =============================================================================
 * 
 * Room Registry — Assign devices to rooms, query by room.
 * 
 * Provides:
 *   - Named rooms (Kitchen, Bedroom, Garage, etc.)
 *   - Assign any device (by MAC) to a room
 *   - Query all devices in a room
 *   - "All lights in Kitchen OFF" type operations
 *   - Persistent storage in NVS
 *   - Max 8 rooms, 4 devices per room
 * 
 * =============================================================================
 * BEGINNER'S GUIDE
 * =============================================================================
 * 
 * WHY ROOMS?
 * ~~~~~~~~~~
 * Without rooms, you control individual devices:
 *     "Turn off Kitchen Light"
 *     "Turn off Kitchen Speaker"
 *     "Turn off Kitchen Socket"
 * 
 * With rooms, you control everything at once:
 *     "Turn off Kitchen"  → all 3 devices go off
 * 
 * 
 * DATA MODEL:
 * ~~~~~~~~~~~
 * 
 *     ┌─────────────────────────────────────────────┐
 *     │  Room: "Kitchen"  (ID: 0)                   │
 *     │  ┌──────────────┐  ┌──────────────┐        │
 *     │  │ Kitchen Light│  │ Temp Sensor  │        │
 *     │  │ AA:BB:CC:... │  │ DD:EE:FF:... │        │
 *     │  │ LIGHT        │  │ SENSOR       │        │
 *     │  └──────────────┘  └──────────────┘        │
 *     └─────────────────────────────────────────────┘
 * 
 *     ┌─────────────────────────────────────────────┐
 *     │  Room: "Bedroom"  (ID: 1)                   │
 *     │  ┌──────────────┐                           │
 *     │  │ Bedside Lamp │                           │
 *     │  │ 11:22:33:... │                           │
 *     │  │ LIGHT        │                           │
 *     │  └──────────────┘                           │
 *     └─────────────────────────────────────────────┘
 * 
 *     ┌─────────────────────────────────────────────┐
 *     │  Room: "Garage"  (ID: 2)                    │
 *     │  ┌──────────────┐  ┌──────────────┐        │
 *     │  │ Garage Door  │  │ Garage Light │        │
 *     │  │ 44:55:66:... │  │ 77:88:99:... │        │
 *     │  │ GARAGE       │  │ LIGHT        │        │
 *     │  └──────────────┘  └──────────────┘        │
 *     └─────────────────────────────────────────────┘
 * 
 * 
 * =============================================================================
 * USAGE
 * =============================================================================
 * 
 *     RoomRegistry& rooms = RoomRegistry::instance();
 *     rooms.begin();
 * 
 *     // Create rooms
 *     int kitchen = rooms.createRoom("Kitchen");
 *     int bedroom = rooms.createRoom("Bedroom");
 *     int garage  = rooms.createRoom("Garage");
 * 
 *     // Assign devices (use MAC address)
 *     rooms.assignDevice(kitchen, light_mac);
 *     rooms.assignDevice(kitchen, sensor_mac);
 *     rooms.assignDevice(garage, garage_door_mac);
 * 
 *     // Query
 *     rooms.getRoomName(kitchen);              // "Kitchen"
 *     rooms.getDeviceRoom(light_mac);          // 0 (kitchen)
 *     rooms.getDevicesInRoom(kitchen, ...);    // list of MACs
 * 
 *     // Room-wide commands
 *     rooms.sendToRoom(kitchen, CmdId::OFF);   // all kitchen devices OFF
 * 
 *     // Move device
 *     rooms.moveDevice(light_mac, bedroom);    // light now in bedroom
 * 
 *     // Persist to NVS (call after changes)
 *     rooms.save();
 * 
 * =============================================================================
 */

#ifndef ROOM_REGISTRY_H
#define ROOM_REGISTRY_H

#include <cstdint>
#include <cstring>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "device_registry.h"
#include "message_protocol.h"
#include "config_store.h"

/* ─── Constants ──────────────────────────────────────────────────────────── */

#define MAX_ROOMS           8
#define MAX_DEVICES_PER_ROOM 4
#define ROOM_NAME_LEN       16
#define ROOM_UNASSIGNED     (-1)

/* ─── Room Slot ──────────────────────────────────────────────────────────── */

struct RoomSlot {
    bool    active;
    char    name[ROOM_NAME_LEN];
    uint8_t device_macs[MAX_DEVICES_PER_ROOM][6];
    uint8_t device_count;
};

/* ─── Room Device Info (returned by queries) ─────────────────────────────── */

struct RoomDeviceInfo {
    uint8_t     mac[6];
    const DeviceEntry* entry;   ///< Pointer into device registry (may be null)
};

/* ─── Main Class ─────────────────────────────────────────────────────────── */

class RoomRegistry {
public:
    static RoomRegistry& instance();
    RoomRegistry(const RoomRegistry&) = delete;
    RoomRegistry& operator=(const RoomRegistry&) = delete;

    /** @brief Initialize and load rooms from NVS */
    esp_err_t begin();

    /* ─── Room Management ──────────────────────────────────────────── */

    /**
     * @brief Create a new room.
     * @param name  Room name (max 15 chars)
     * @return Room index (0-7), or -1 if full
     */
    int createRoom(const char* name);

    /** @brief Delete a room (unassigns all devices) */
    esp_err_t deleteRoom(int room_id);

    /** @brief Rename a room */
    esp_err_t renameRoom(int room_id, const char* name);

    /** @brief Get room name */
    const char* getRoomName(int room_id) const;

    /** @brief Get number of active rooms */
    uint8_t getRoomCount() const;

    /** @brief Check if room index is valid and active */
    bool isValidRoom(int room_id) const;

    /* ─── Device Assignment ────────────────────────────────────────── */

    /**
     * @brief Assign a device to a room.
     * If device is already in another room, it gets moved.
     * @param room_id  Target room
     * @param mac      Device MAC address
     * @return ESP_OK, ESP_ERR_NO_MEM if room full
     */
    esp_err_t assignDevice(int room_id, const uint8_t mac[6]);

    /** @brief Remove a device from its room (unassign) */
    esp_err_t unassignDevice(const uint8_t mac[6]);

    /** @brief Move device to a different room */
    esp_err_t moveDevice(const uint8_t mac[6], int new_room_id);

    /**
     * @brief Find which room a device is in.
     * @return Room index, or ROOM_UNASSIGNED (-1)
     */
    int getDeviceRoom(const uint8_t mac[6]) const;

    /* ─── Queries ──────────────────────────────────────────────────── */

    /**
     * @brief Get all devices in a room.
     * @param room_id   Room to query
     * @param out       Output array
     * @param max_count Size of output array
     * @return Number of devices found
     */
    uint8_t getDevicesInRoom(int room_id, RoomDeviceInfo* out,
                              uint8_t max_count) const;

    /** @brief Get count of devices in a room */
    uint8_t getDeviceCountInRoom(int room_id) const;

    /**
     * @brief Get all devices of a specific role in a room.
     * E.g., "all lights in Kitchen"
     */
    uint8_t getDevicesByRoleInRoom(int room_id, DeviceRole role,
                                     RoomDeviceInfo* out, uint8_t max_count) const;

    /* ─── Room-Wide Commands ───────────────────────────────────────── */

    /**
     * @brief Send a command to ALL devices in a room.
     * E.g., sendToRoom(kitchen, CmdId::OFF) → everything off.
     */
    esp_err_t sendToRoom(int room_id, CmdId cmd,
                          const uint8_t* payload = nullptr, uint8_t len = 0);

    /**
     * @brief Send a command to all devices of a role in a room.
     * E.g., sendToRoleInRoom(kitchen, DeviceRole::LIGHT, CmdId::OFF)
     *       → only kitchen lights off, sensor stays.
     */
    esp_err_t sendToRoleInRoom(int room_id, DeviceRole role, CmdId cmd,
                                const uint8_t* payload = nullptr, uint8_t len = 0);

    /* ─── Persistence ──────────────────────────────────────────────── */

    /** @brief Save room assignments to NVS */
    esp_err_t save();

    /** @brief Load room assignments from NVS */
    esp_err_t load();

    /** @brief Clear all rooms and NVS data */
    esp_err_t clearAll();

    /* ─── Iteration ────────────────────────────────────────────────── */

    /** @brief Get room slot by index (for UI listing) */
    const RoomSlot* getRoom(int room_id) const;

private:
    RoomRegistry();
    ~RoomRegistry() = default;

    int findDeviceInRoom(int room_id, const uint8_t mac[6]) const;
    void removeDeviceFromRoom(int room_id, int device_index);

    RoomSlot _rooms[MAX_ROOMS];
    mutable SemaphoreHandle_t _mutex;  // Thread safety mutex (mutable for const methods)
};

#endif // ROOM_REGISTRY_H
