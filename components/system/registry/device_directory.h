/*
 * =============================================================================
 * FILE:        device_directory.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x) + host unit tests
 * =============================================================================
 *
 * Protocol v2 — who is on the network, indexed by UID.
 *
 * Replaces the MAC-keyed device_registry. The behavioural difference that
 * matters: a device's UID is assigned, not derived from hardware, so
 * replacing a failed board keeps its identity, its room, its name, and every
 * scene and mode that references it.
 *
 * =============================================================================
 * WHAT IT STORES, AND WHERE EACH FIELD COMES FROM
 * =============================================================================
 *
 *     uid, device_type, name, room_uid   pairing (user-driven)
 *     supported_transports, fw_version   the device's announcements
 *     link_addr, default_transport       observed traffic (peerSeen)
 *     state_flags, last_seen_ms          heartbeats
 *
 * The split matters: pairing data is authoritative and persists to NVS,
 * observed data is a cache that rebuilds itself from traffic and is never
 * written to flash. Persisting last_seen would burn erase cycles for nothing.
 *
 * =============================================================================
 * USAGE
 * =============================================================================
 *
 *     DeviceDirectory& dir = DeviceDirectory::instance();
 *     dir.begin();
 *
 *     // Feed the protocol its routing:
 *     Protocol::instance().setPeerLookup(
 *         [&dir](uint16_t uid, PeerRoute& out) { return dir.route(uid, out); });
 *     Protocol::instance().setPeerSeenCallback(
 *         [&dir](uint16_t uid, Transport via, const uint8_t* mac) {
 *             dir.peerSeen(uid, via, mac);
 *         });
 *
 *     // After the user confirms a pairing:
 *     dir.add(0x0142, DeviceType::LIGHT, "Kitchen Light", kitchen_uid);
 *
 * =============================================================================
 */

#ifndef DEVICE_DIRECTORY_H
#define DEVICE_DIRECTORY_H

#include <cstdint>
#include <functional>

#include "esp_err.h"

#include "protocol.h"
#include "protocol_packet.h"
#include "protocol_types.h"
#include "registry_limits.h"

/* ─── Entry ──────────────────────────────────────────────────────────────── */

/** One known device. */
struct DeviceEntry {
    /* Persisted: assigned during pairing. */
    uint16_t   uid          = UID_BROADCAST;
    DeviceType type         = DeviceType::UNKNOWN;
    uint16_t   room_uid     = UID_NONE;
    char       name[REGISTRY_NAME_LEN] = {0};

    /* Learned from announcements. */
    uint8_t    supported_transports = 0;
    uint16_t   fw_version   = 0;
    uint8_t    hw_revision  = 0;

    /* Observed from traffic; never persisted. */
    uint8_t    link_addr[PROTO_LINK_ADDR_LEN] = {0};
    bool       link_addr_valid = false;
    Transport  default_transport = Transport::ESPNOW;
    int64_t    last_seen_us = 0;
    uint8_t    state_flags  = STATE_OFFLINE;

    bool       used         = false;

    /** True if this device is currently considered reachable. */
    bool isOnline() const { return (state_flags & STATE_ONLINE) != 0; }

    /** True if the controller has told it to stop heartbeating. */
    bool isSuppressed() const { return (state_flags & STATE_SUPPRESSED) != 0; }
};

/** Why a directory callback fired. */
enum class DirectoryEvent : uint8_t {
    ADDED,          ///< A device was paired in
    REMOVED,        ///< A device was unpaired or the directory was cleared
    ONLINE,         ///< Went from silent to reachable
    OFFLINE,        ///< Exceeded DEVICE_OFFLINE_MS without being heard from
    UPDATED,        ///< Name, room, or advertised capabilities changed
};

using DirectoryEventFn =
    std::function<void(DirectoryEvent event, const DeviceEntry& entry)>;

/* ─── Directory ──────────────────────────────────────────────────────────── */

class DeviceDirectory {
public:
    static DeviceDirectory& instance();

    DeviceDirectory(const DeviceDirectory&)            = delete;
    DeviceDirectory& operator=(const DeviceDirectory&) = delete;

    /** @brief Load the persisted device table from NVS. */
    esp_err_t begin();

    /* ─── Pairing ──────────────────────────────────────────────────────── */

    /**
     * @brief Add or update a paired device. Persists immediately.
     *
     * @param uid       Must be assignable (not broadcast or sentinel).
     * @param type      Declared device type.
     * @param name      Display name; truncated to REGISTRY_NAME_LEN-1.
     * @param room_uid  Owning room, or UID_NONE.
     *
     * @retval ESP_OK
     * @retval ESP_ERR_INVALID_ARG  Reserved UID.
     * @retval ESP_ERR_NO_MEM       Directory is full (MAX_DEVICES).
     */
    esp_err_t add(uint16_t uid, DeviceType type, const char* name,
                  uint16_t room_uid = UID_NONE);

    /** @brief Forget a device entirely. Persists immediately. */
    esp_err_t remove(uint16_t uid);

    /** @brief Rename. Persists immediately. */
    esp_err_t rename(uint16_t uid, const char* name);

    /** @brief Move to a different room (UID_NONE detaches). Persists. */
    esp_err_t setRoom(uint16_t uid, uint16_t room_uid);

    /**
     * @brief Pick an unused UID for a newly discovered device.
     *
     * Allocates from UID_DEVICE_FIRST upward, leaving 0x0001-0x00FF free for
     * controllers. Returns UID_BROADCAST if the space is exhausted.
     */
    uint16_t allocateUid() const;

    /* ─── Lookup ───────────────────────────────────────────────────────── */

    /** @return The entry for @p uid, or nullptr if unknown. */
    const DeviceEntry* find(uint16_t uid) const;

    /** @return True if @p uid is a known device. */
    bool contains(uint16_t uid) const { return find(uid) != nullptr; }

    /**
     * @brief Resolve @p uid into everything the protocol needs to reach it.
     *
     * This is the PeerLookupFn the Protocol is wired to.
     * @return False if @p uid is unknown.
     */
    bool route(uint16_t uid, PeerRoute& out) const;

    /** Number of devices currently paired. */
    uint16_t count() const { return _count; }

    /** Number currently flagged online. */
    uint16_t onlineCount() const;

    /**
     * @brief Visit every paired device.
     *
     * Iteration order is slot order, which is stable but not meaningful.
     * Return false from @p fn to stop early.
     */
    void forEach(const std::function<bool(const DeviceEntry&)>& fn) const;

    /** @brief Visit every device assigned to @p room_uid. */
    void forEachInRoom(uint16_t room_uid,
                       const std::function<bool(const DeviceEntry&)>& fn) const;

    /* ─── Observation ──────────────────────────────────────────────────── */

    /**
     * @brief Record that @p uid was heard from.
     *
     * Wired to Protocol's peer-seen callback. Refreshes last_seen, marks the
     * device online, learns its link address, and adopts @p via as the
     * default transport — the path a reply actually arrived on is the best
     * evidence of what will work next time.
     *
     * Unknown UIDs are ignored: a device only enters the directory through
     * pairing, never by talking.
     */
    void peerSeen(uint16_t uid, Transport via, const uint8_t* link_addr);

    /** @brief Fold an announcement's advertised capabilities into the entry. */
    void applyAnnouncement(const AnnouncementPacket& pkt);

    /** @brief Update the cached state flags from a heartbeat. */
    void applyHeartbeat(uint16_t uid, uint8_t status_flags);

    /** @brief Set or clear the suppression flag for @p uid. */
    void setSuppressed(uint16_t uid, bool suppressed);

    /**
     * @brief Mark devices silent for longer than DEVICE_OFFLINE_MS offline.
     *
     * Call periodically (once a minute is plenty). Suppressed devices are
     * skipped — they were told to stop talking, so silence is expected and
     * must not be read as failure.
     *
     * @return Number of devices that transitioned to offline.
     */
    uint16_t sweepStale();

    /* ─── Persistence ──────────────────────────────────────────────────── */

    /** @brief Write the paired-device table to NVS. */
    esp_err_t save() const;

    /** @brief Reload from NVS, discarding in-RAM changes. */
    esp_err_t load();

    /** @brief Forget every device. Persists. */
    esp_err_t clear();

    /* ─── Events ───────────────────────────────────────────────────────── */

    void setEventCallback(DirectoryEventFn fn) { _on_event = std::move(fn); }

private:
    DeviceDirectory() = default;

    DeviceEntry* findMutable(uint16_t uid);
    DeviceEntry* findFreeSlot();
    void         notify(DirectoryEvent event, const DeviceEntry& entry) const;

    DeviceEntry      _devices[MAX_DEVICES];
    uint16_t         _count = 0;
    bool             _ready = false;
    DirectoryEventFn _on_event;
};

#endif /* DEVICE_DIRECTORY_H */
