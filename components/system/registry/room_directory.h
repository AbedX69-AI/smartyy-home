/*
 * =============================================================================
 * FILE:        room_directory.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x) + host unit tests
 * =============================================================================
 *
 * Protocol v2 — rooms, keyed by room UID.
 *
 * =============================================================================
 * MEMBERSHIP LIVES ON THE DEVICE, NOT THE ROOM
 * =============================================================================
 *
 * A room does *not* hold a list of its devices. Each DeviceEntry carries a
 * room_uid, and "the devices in room X" is a query over the device directory.
 *
 * v1 kept both sides — a device knew its room and a room held an array of
 * device slots — which meant every add, remove, move and delete had to update
 * two structures in lockstep. Any missed path left a device in a room that
 * did not think it owned it, or a room pointing at a slot that had been
 * reused. One-sided membership makes that class of bug unrepresentable, at
 * the cost of an O(n) scan over at most 256 entries when listing a room.
 *
 * =============================================================================
 * USAGE
 * =============================================================================
 *
 *     RoomDirectory& rooms = RoomDirectory::instance();
 *     rooms.begin();
 *
 *     const uint16_t kitchen = rooms.create("Kitchen");
 *     DeviceDirectory::instance().setRoom(0x0142, kitchen);
 *
 *     rooms.forEachDevice(kitchen, [](const DeviceEntry& d) {
 *         ESP_LOGI(TAG, "  %s", d.name);
 *         return true;
 *     });
 *
 * =============================================================================
 */

#ifndef ROOM_DIRECTORY_H
#define ROOM_DIRECTORY_H

#include <cstdint>
#include <functional>

#include "esp_err.h"

#include "device_directory.h"
#include "protocol_types.h"
#include "registry_limits.h"

/** Sentinel mode id meaning "no mode has been applied to this room". */
#define MODE_NONE       0x0000

/* ─── Entry ──────────────────────────────────────────────────────────────── */

/** One room. */
struct RoomEntry {
    uint16_t uid          = UID_NONE;
    char     name[ROOM_NAME_LEN] = {0};

    /** Mode currently applied, or MODE_NONE. */
    uint16_t current_mode = MODE_NONE;

    /**
     * Mode restored on boot and by "reset this room".
     * MODE_NONE leaves devices wherever they were.
     */
    uint16_t default_mode = MODE_NONE;

    /**
     * UID of the room controller that owns this room, or UID_NONE if the
     * room is managed directly by the main controller.
     */
    uint16_t controller_uid = UID_NONE;

    bool     used         = false;
};

/* ─── Directory ──────────────────────────────────────────────────────────── */

class RoomDirectory {
public:
    static RoomDirectory& instance();

    RoomDirectory(const RoomDirectory&)            = delete;
    RoomDirectory& operator=(const RoomDirectory&) = delete;

    /** @brief Load the persisted room table from NVS. */
    esp_err_t begin();

    /* ─── Rooms ────────────────────────────────────────────────────────── */

    /**
     * @brief Create a room and allocate it a UID.
     *
     * Room UIDs come from the same space as device UIDs so a room controller
     * can be addressed as both a room and a device without ambiguity.
     *
     * @return The new room's UID, or UID_NONE if the table is full.
     */
    uint16_t create(const char* name);

    /**
     * @brief Create a room with a specific UID (used when adopting a room
     *        controller that already has one).
     *
     * @retval ESP_ERR_INVALID_ARG  Reserved UID.
     * @retval ESP_ERR_INVALID_STATE  UID already in use.
     * @retval ESP_ERR_NO_MEM       Table full.
     */
    esp_err_t createWithUid(uint16_t room_uid, const char* name);

    /**
     * @brief Delete a room and detach every device in it.
     *
     * Devices are not deleted — they return to room UID_NONE and stay
     * paired, because losing a room should not mean re-pairing its hardware.
     */
    esp_err_t remove(uint16_t room_uid);

    esp_err_t rename(uint16_t room_uid, const char* name);

    /** @brief Record which mode is currently applied. Persists. */
    esp_err_t setCurrentMode(uint16_t room_uid, uint16_t mode_id);

    /** @brief Set the mode applied on boot. Persists. */
    esp_err_t setDefaultMode(uint16_t room_uid, uint16_t mode_id);

    /** @brief Attach a room controller to this room. Persists. */
    esp_err_t setController(uint16_t room_uid, uint16_t controller_uid);

    /* ─── Lookup ───────────────────────────────────────────────────────── */

    const RoomEntry* find(uint16_t room_uid) const;

    /** @brief Find by display name, case-sensitive. @return nullptr if absent. */
    const RoomEntry* findByName(const char* name) const;

    bool contains(uint16_t room_uid) const { return find(room_uid) != nullptr; }

    uint16_t count() const { return _count; }

    /** @brief Visit every room. Return false from @p fn to stop. */
    void forEach(const std::function<bool(const RoomEntry&)>& fn) const;

    /* ─── Membership (queried from the device directory) ───────────────── */

    /** @brief Visit every device assigned to @p room_uid. */
    void forEachDevice(uint16_t room_uid,
                       const std::function<bool(const DeviceEntry&)>& fn) const;

    /** @return How many devices are assigned to @p room_uid. */
    uint16_t deviceCount(uint16_t room_uid) const;

    /**
     * @brief Check whether a room has room for one more device.
     *
     * Enforced here rather than in DeviceDirectory::setRoom() so the limit
     * lives with the concept it belongs to.
     */
    bool hasSpace(uint16_t room_uid) const {
        return deviceCount(room_uid) < MAX_DEVICES_PER_ROOM;
    }

    /* ─── Persistence ──────────────────────────────────────────────────── */

    esp_err_t save() const;
    esp_err_t load();
    esp_err_t clear();

private:
    RoomDirectory() = default;

    RoomEntry* findMutable(uint16_t room_uid);
    RoomEntry* findFreeSlot();
    uint16_t   allocateRoomUid() const;

    RoomEntry _rooms[MAX_ROOMS];
    uint16_t  _count = 0;
    bool      _ready = false;
};

#endif /* ROOM_DIRECTORY_H */
