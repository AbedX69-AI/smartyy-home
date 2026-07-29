/*
 * =============================================================================
 * FILE:        room_modes.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x) + host unit tests
 * =============================================================================
 *
 * Protocol v2 — room modes, user overrides, and snap-back.
 *
 * A *mode* is a named set of device states for one room: "Sleep" dims the
 * lights and locks the door, "Outside" turns everything off. Applying a mode
 * sends each device the command that puts it in the recorded state.
 *
 * =============================================================================
 * OVERRIDE AND SNAP-BACK
 * =============================================================================
 *
 *   t=0    "Outside" applied. Kitchen light target = OFF. Light goes off.
 *   t=2m   User taps the kitchen light on.
 *          -> The light is ON, but the mode still says OFF.
 *          -> Recorded as an override. The mode is NOT cancelled.
 *   t=30m  User re-applies "Outside".
 *          -> Overrides for the room are cleared and every device is
 *             commanded back to its mode target. The light goes off again.
 *
 * The override exists so the UI can show "3 devices differ from Sleep" and so
 * re-applying a mode is meaningful rather than a no-op. Without it, a mode
 * that had been manually adjusted would look identical to one that had not.
 *
 * =============================================================================
 * RECORDING USES CACHED STATE, NOT QUERY_STATE ROUND TRIPS
 * =============================================================================
 *
 * The design document records a mode by sending QUERY_STATE to every device in
 * the room and waiting up to 5 s for each reply. On a room of twelve devices
 * that is a UI that hangs for a minute, and it fails outright if one device is
 * asleep or briefly out of range.
 *
 * Instead the engine keeps the last status each device reported — heartbeats
 * already carry exactly that payload, in exactly the STATE_RESPONSE layout —
 * and records from the cache. Recording is instant, cannot fail, and works for
 * a device that is momentarily unreachable. The cost is that a state older
 * than the last heartbeat may be captured; `stateAgeMs()` lets a caller check,
 * and a controller that wants freshness can broadcast a WAKE_POLL first.
 *
 * =============================================================================
 * STORAGE
 * =============================================================================
 *
 * 64 rooms x 16 modes x ~350 B is far too much to hold resident, so modes live
 * in NVS and exactly one is loaded at a time. Overrides are RAM-only: they are
 * transient by definition, cleared whenever a mode is applied, and persisting
 * them would mean restoring a stale "user changed this" flag after a reboot.
 *
 * =============================================================================
 */

#ifndef ROOM_MODES_H
#define ROOM_MODES_H

#include <cstdint>
#include <functional>

#include "esp_err.h"

#include "device_directory.h"
#include "protocol.h"
#include "protocol_types.h"
#include "registry_limits.h"
#include "room_directory.h"

/* ─── Built-in modes ─────────────────────────────────────────────────────── */

/** Every room gets these three. IDs are fixed so a UI can rely on them. */
#define MODE_ID_OUTSIDE 0x0001
#define MODE_ID_SLEEP   0x0002
#define MODE_ID_HOME    0x0003

/** First id handed out to a user-created mode. */
#define MODE_ID_CUSTOM_FIRST 0x0010

/* ─── One device's target within a mode ──────────────────────────────────── */

/**
 * What a mode wants one device to do.
 *
 * Stored as a *command*, not as a status snapshot. Applying a mode is then a
 * straight replay with no interpretation, and the per-type translation happens
 * once at record time rather than on every apply.
 */
struct __attribute__((packed)) ModeDeviceState {
    uint16_t uid;
    uint8_t device_type;
    uint8_t function_code;
    uint8_t param_len;
    uint8_t params[6];
};
static_assert(sizeof(ModeDeviceState) == 11, "ModeDeviceState layout drifted");

/** A named set of device targets for one room. */
struct RoomMode {
    uint16_t mode_id         = 0;
    uint16_t room_uid        = UID_NONE;
    char name[MODE_NAME_LEN] = {0};
    uint8_t state_count      = 0;
    ModeDeviceState states[MAX_DEVICES_PER_ROOM];
};

/* ─── Override ───────────────────────────────────────────────────────────── */

/**
 * A device a user has changed away from the active mode's target.
 *
 * Timestamps are milliseconds in a uint32 rather than the int64 microseconds
 * used elsewhere. 512 of these are resident, and the 8 bytes an int64 costs
 * (plus its alignment padding) is 6 KB of SRAM to store a value only ever
 * used for display. Unsigned subtraction stays correct across the ~49-day
 * wrap for any interval shorter than that, which an override always is.
 */
struct __attribute__((packed)) ModeOverride {
    uint16_t uid          = UID_BROADCAST;
    uint16_t room_uid     = UID_NONE;
    uint8_t function_code = 0;  ///< What the user asked for
    uint8_t param_len     = 0;
    uint8_t params[6]     = {0};
    uint32_t since_ms     = 0;
    bool used             = false;
};

/* ─── State cache ────────────────────────────────────────────────────────── */

/**
 * Last status a device reported, in its STATE_RESPONSE layout.
 *
 * `type` is stored as the raw byte rather than the enum, and the timestamp as
 * uint32 milliseconds, for the same reason as ModeOverride: 256 of these are
 * resident and an enum's 4 bytes plus an int64's 8 would cost 5 KB to hold
 * information a uint8 and a uint32 carry perfectly well.
 */
struct __attribute__((packed)) CachedState {
    uint16_t uid                  = UID_BROADCAST;
    uint8_t device_type           = 0;
    uint8_t len                   = 0;
    uint8_t data[PROTO_PARAM_MAX] = {0};
    uint32_t at_ms                = 0;
    bool used                     = false;
};

/* ─── State to command translation ───────────────────────────────────────── */

/**
 * @brief Translate a device's reported status into the command that recreates
 *        it.
 *
 * The one piece of per-device-type knowledge in the mode system. A light
 * reporting `[off, 80, r, g, b, ct]` becomes `FnLight::OFF` with no
 * parameters, not "set brightness 80 while off".
 *
 * Pure and free of ESP-IDF, so every type's mapping is unit-testable.
 *
 * @param type    Device type the status came from.
 * @param status  STATE_RESPONSE payload.
 * @param len     Its length.
 * @param out     Receives the command. Untouched on failure.
 * @return false if @p type has no controllable state (a sensor), or @p len is
 *         too short for that type.
 */
bool modeStateToCommand(DeviceType type, const uint8_t* status, uint8_t len, ModeDeviceState& out);

/** @brief True if @p type has state a mode can meaningfully set. */
bool modeTypeIsControllable(DeviceType type);

/* ─── Engine ─────────────────────────────────────────────────────────────── */

/** Fired when a room's active mode changes. */
using ModeAppliedFn =
        std::function<void(uint16_t room_uid, uint16_t mode_id, uint8_t devices_commanded)>;

/** Fired when a device drifts from, or returns to, its mode target. */
using OverrideChangedFn = std::function<void(uint16_t room_uid, uint16_t uid, bool overridden)>;

class ModeEngine {
public:
    static ModeEngine& instance();

    ModeEngine(const ModeEngine&)            = delete;
    ModeEngine& operator=(const ModeEngine&) = delete;

    /** @brief Load nothing eagerly; just make the engine usable. */
    esp_err_t begin();

    /* ─── State cache ──────────────────────────────────────────────────── */

    /**
     * @brief Record a device's reported status.
     *
     * Wire this into the heartbeat observer and the protocol's state handler.
     * Modes are recorded from this cache.
     */
    void observeState(uint16_t uid, DeviceType type, const uint8_t* status, uint8_t len);

    /** @return Milliseconds since @p uid last reported, or -1 if never. */
    int64_t stateAgeMs(uint16_t uid) const;

    /** @return Cached state for @p uid, or nullptr. */
    const CachedState* cachedState(uint16_t uid) const;

    /* ─── Modes ────────────────────────────────────────────────────────── */

    /**
     * @brief Create the three built-in modes for a room.
     *
     * Outside and Sleep are seeded from sensible defaults per device type;
     * Home is recorded from whatever the room currently looks like. Safe to
     * call repeatedly — existing modes are not overwritten.
     */
    esp_err_t seedBuiltIns(uint16_t room_uid);

    /**
     * @brief Snapshot the room's current state as a mode.
     *
     * @param room_uid  Room to capture.
     * @param mode_id   Id to store under, or 0 to allocate a custom one.
     * @param name      Display name.
     * @param out_id    Receives the id used. May be nullptr.
     *
     * @retval ESP_OK
     * @retval ESP_ERR_NOT_FOUND      Unknown room.
     * @retval ESP_ERR_NO_MEM         No free custom mode id.
     * @retval ESP_ERR_INVALID_SIZE   Room holds more devices than a mode can.
     */
    esp_err_t recordMode(uint16_t room_uid, uint16_t mode_id, const char* name,
                         uint16_t* out_id = nullptr);

    /**
     * @brief Apply a mode: clear the room's overrides, command every device.
     *
     * Devices that are offline are skipped rather than blocking the rest —
     * a mode that cannot fully apply should still do what it can, and the
     * return value reports how much landed.
     *
     * @param out_commanded  Devices successfully commanded. May be nullptr.
     *
     * @retval ESP_OK             Mode applied (possibly partially).
     * @retval ESP_ERR_NOT_FOUND  No such mode for that room.
     */
    esp_err_t applyMode(uint16_t room_uid, uint16_t mode_id, uint8_t* out_commanded = nullptr);

    /** @brief Re-apply the room's active mode, undoing every override. */
    esp_err_t snapBack(uint16_t room_uid, uint8_t* out_commanded = nullptr);

    /** @brief Load a mode from NVS. @return false if absent. */
    bool loadMode(uint16_t room_uid, uint16_t mode_id, RoomMode& out) const;

    /** @brief Write a mode to NVS. */
    esp_err_t saveMode(const RoomMode& mode);

    /** @brief Delete a mode. Built-ins can be deleted; they can be re-seeded. */
    esp_err_t deleteMode(uint16_t room_uid, uint16_t mode_id);

    /** @brief True if the room has a mode with this id. */
    bool hasMode(uint16_t room_uid, uint16_t mode_id) const;

    /* ─── Overrides ────────────────────────────────────────────────────── */

    /**
     * @brief Note that a user commanded a device directly.
     *
     * Call from wherever user-initiated commands are dispatched. If the
     * command matches the active mode's target for that device the override is
     * cleared rather than recorded — returning a device to its mode target by
     * hand should not leave it flagged as drifted.
     */
    void noteUserCommand(uint16_t uid, uint8_t function_code, const uint8_t* params, uint8_t len);

    /** @return True if @p uid currently differs from its mode target. */
    bool isOverridden(uint16_t uid) const;

    /** @return How many devices in @p room_uid differ from the active mode. */
    uint16_t overrideCount(uint16_t room_uid) const;

    /** @brief Forget every override for a room, without commanding anything. */
    void clearOverrides(uint16_t room_uid);

    /** @brief Visit each active override. Return false from @p fn to stop. */
    void forEachOverride(const std::function<bool(const ModeOverride&)>& fn) const;

    /* ─── Events ───────────────────────────────────────────────────────── */

    void setModeAppliedCallback(ModeAppliedFn fn) { _on_applied = std::move(fn); }
    void setOverrideCallback(OverrideChangedFn fn) { _on_override = std::move(fn); }

private:
    ModeEngine() = default;

    CachedState* cacheSlot(uint16_t uid);
    ModeOverride* overrideSlot(uint16_t uid);
    ModeOverride* findOverride(uint16_t uid);
    uint16_t allocateModeId(uint16_t room_uid) const;
    void modeKey(uint16_t room_uid, uint16_t mode_id, char* out, size_t out_len) const;

    CachedState _cache[MAX_DEVICES];
    ModeOverride _overrides[MAX_DEVICE_OVERRIDES];
    bool _ready = false;

    ModeAppliedFn _on_applied;
    OverrideChangedFn _on_override;
};

#endif /* ROOM_MODES_H */
