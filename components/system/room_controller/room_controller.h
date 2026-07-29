/*
 * =============================================================================
 * FILE:        room_controller.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x) + host unit tests
 * =============================================================================
 *
 * Protocol v2 — standalone room controller.
 *
 * A room controller owns the devices in one room. It works with no main
 * controller present at all — that is the point of it — and, when a main
 * controller does exist, it relays commands to devices the main cannot reach
 * directly and publishes its inventory so the main knows what is there.
 *
 * =============================================================================
 * TWO MODES
 * =============================================================================
 *
 *   STANDALONE       No main controller known. The room controller is the
 *                    authority: local UI, local modes, local scheduling. This
 *                    is a complete product on its own.
 *
 *   PAIRED_TO_MAIN   A main controller has adopted it. It still runs the room
 *                    exactly as before — losing the main must never take the
 *                    room down — but additionally relays and reports.
 *
 * The transition is one-way in normal use and costs nothing: nothing in the
 * room's own behaviour depends on which mode it is in.
 *
 * =============================================================================
 * RELAYING
 * =============================================================================
 *
 *   main 0x0001 ──── "light 0x0142 to 65%" ────► (out of range)
 *        │
 *        └──────────────────────────────────────► room ctrl 0x0100
 *                                                      │ dst is one of mine
 *                                                      ▼
 *                                                  light 0x0142
 *                                                      │ ACK to 0x0001
 *        ◄───── relayed ACK ────── room ctrl 0x0100 ◄──┘
 *
 * The forwarded frame keeps the original src_uid, so the device ACKs the main
 * controller rather than the relay. If the main could hear that ACK it would
 * not have needed the relay, so the room controller catches it and passes it
 * on — see ForeignAckFn in protocol.h.
 *
 * Relays are tracked briefly so an unrelated ACK cannot be laundered through
 * the room controller, and so a lost reply does not leak a table slot.
 *
 * =============================================================================
 */

#ifndef ROOM_CONTROLLER_H
#define ROOM_CONTROLLER_H

#include <cstdint>
#include <functional>

#include "esp_err.h"

#include "device_directory.h"
#include "protocol.h"
#include "protocol_packet.h"
#include "protocol_types.h"
#include "registry_limits.h"

/* ─── Tunables ───────────────────────────────────────────────────────────── */

/**
 * How long a forwarded command waits for its ACK before the relay slot is
 * reclaimed. Comfortably longer than one transport attempt (3 s) so a device
 * that answers on the second try is still relayed, short enough that a silent
 * device does not hold a slot for a whole fallback chain.
 */
#define RELAY_TIMEOUT_MS 8000

/** Concurrent relays in flight. */
#define MAX_RELAYS 8

/** How often the inventory is re-published while paired to a main. */
#define DEVICE_LIST_INTERVAL_MS 300000 /* 5 minutes */

/*
 * A room caps at MAX_DEVICES_PER_ROOM devices and one DEVICE_LIST frame
 * carries DEVICE_LIST_ENTRIES_MAX, and today both are 32 — so an inventory
 * always fits in a single fragment and publishDeviceList()'s loop runs once.
 *
 * The fragmentation path is kept because it is correct and costs nothing, and
 * because raising MAX_DEVICES_PER_ROOM is a plausible future change that would
 * otherwise silently truncate every room's inventory at 32. This assert is
 * here so that change is a compile error to think about rather than a bug to
 * discover.
 */
static_assert(MAX_DEVICES_PER_ROOM <= DEVICE_LIST_ENTRIES_MAX * 255,
              "a room inventory must fit in at most 255 fragments");

/* ─── Mode ───────────────────────────────────────────────────────────────── */

enum class RoomControllerMode : uint8_t {
    STANDALONE     = 0,  ///< No main controller; this node is the authority
    PAIRED_TO_MAIN = 1,  ///< Adopted by a main controller
};

/** One command forwarded on behalf of a remote sender, awaiting its ACK. */
struct RelayEntry {
    uint8_t seq_id      = 0;
    uint16_t origin_uid = UID_BROADCAST;  ///< Who to send the ACK back to
    uint16_t target_uid = UID_BROADCAST;  ///< Which local device
    uint32_t at_ms      = 0;
    bool used           = false;
};

/** Fired when the controller adopts, or loses, a main controller. */
using RoomModeChangedFn = std::function<void(RoomControllerMode mode, uint16_t main_uid)>;

/* ─── Agent ──────────────────────────────────────────────────────────────── */

class RoomControllerAgent {
public:
    static RoomControllerAgent& instance();

    RoomControllerAgent(const RoomControllerAgent&)            = delete;
    RoomControllerAgent& operator=(const RoomControllerAgent&) = delete;

    /**
     * @brief Start running a room.
     *
     * @param room_uid  The room this controller owns. Devices carrying this
     *                  room in the directory are "local".
     */
    esp_err_t begin(uint16_t room_uid);

    /** @brief Periodic work: expire stale relays, re-publish inventory. */
    void update();

    /* ─── Mode ─────────────────────────────────────────────────────────── */

    RoomControllerMode mode() const { return _mode; }
    bool isStandalone() const { return _mode == RoomControllerMode::STANDALONE; }

    /** UID of the main controller, or UID_NONE while standalone. */
    uint16_t mainUid() const { return _main_uid; }

    /** The room this controller owns. */
    uint16_t roomUid() const { return _room_uid; }

    /**
     * @brief Adopt a main controller and publish the inventory to it.
     *
     * Idempotent: adopting the same main twice is a no-op.
     */
    esp_err_t adoptMain(uint16_t main_uid);

    /**
     * @brief Return to standalone.
     *
     * The room keeps working exactly as it did — that is the whole point of
     * the mode being a detail rather than a dependency.
     */
    esp_err_t releaseMain();

    /* ─── Inventory ────────────────────────────────────────────────────── */

    /**
     * @brief Publish the room's devices to the main controller.
     *
     * Fragmented when the room holds more devices than one frame carries.
     *
     * @retval ESP_OK                 Sent (possibly as several fragments).
     * @retval ESP_ERR_INVALID_STATE  Standalone; there is nobody to tell.
     */
    esp_err_t publishDeviceList();

    /** @return Devices currently assigned to this room. */
    uint16_t localDeviceCount() const;

    /** @return True if @p uid is a device in this controller's room. */
    bool isLocalDevice(uint16_t uid) const;

    /* ─── Relaying (wired into Protocol's foreign hooks) ───────────────── */

    /**
     * @brief Consider relaying a message addressed to another device.
     *
     * @return true if the frame was claimed and forwarded.
     */
    bool onForeignMessage(const MessagePacket& pkt, Transport via, const uint8_t* link_addr);

    /**
     * @brief Consider relaying an ACK back to whoever we forwarded for.
     *
     * @return true if the ACK matched a relay in flight and was passed on.
     */
    bool onForeignAck(const AckPacket& pkt, Transport via, const uint8_t* link_addr);

    /** Relays currently awaiting an ACK. */
    uint8_t relaysInFlight() const;

    /* ─── Diagnostics ──────────────────────────────────────────────────── */

    struct Stats {
        uint32_t relayed         = 0;  ///< Commands forwarded
        uint32_t relay_acks      = 0;  ///< ACKs passed back
        uint32_t relay_timeouts  = 0;  ///< Forwards that never answered
        uint32_t lists_published = 0;
    };
    const Stats& stats() const { return _stats; }

    void setModeCallback(RoomModeChangedFn fn) { _on_mode = std::move(fn); }

private:
    RoomControllerAgent() = default;

    RelayEntry* relaySlot();
    RelayEntry* findRelay(uint8_t seq_id, uint16_t target_uid);
    void expireRelays();

    uint16_t _room_uid       = UID_NONE;
    uint16_t _main_uid       = UID_NONE;
    RoomControllerMode _mode = RoomControllerMode::STANDALONE;
    RelayEntry _relays[MAX_RELAYS];
    uint32_t _last_list_ms = 0;
    bool _ready            = false;
    Stats _stats;
    RoomModeChangedFn _on_mode;
};

#endif /* ROOM_CONTROLLER_H */
