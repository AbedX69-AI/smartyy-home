/*
 * =============================================================================
 * FILE:        device_identity.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x)
 * =============================================================================
 *
 * Protocol v2 — who this device is, persisted across reboots.
 *
 * In v1 a device's identity was its MAC: implicit, unchangeable, and lost the
 * moment you swapped the board. In v2 identity is an assigned 2-byte UID held
 * in NVS, so replacing dead hardware is a re-flash plus a UID write rather
 * than a re-pair of every controller that knew the old MAC.
 *
 * =============================================================================
 * LIFECYCLE
 * =============================================================================
 *
 *     factory fresh          paired                     factory reset
 *     uid = UID_BROADCAST -> uid = 0x0142            -> uid = UID_BROADCAST
 *     isPaired() == false    isPaired() == true         isPaired() == false
 *     announces on loop      heartbeats every 2 min     announces on loop
 *
 * A device with no UID broadcasts AnnouncementPackets until a controller
 * answers with FnCommon::PAIR_DEVICE. See pairing.h for the other half.
 *
 * =============================================================================
 * USAGE
 * =============================================================================
 *
 *     DeviceIdentity& me = DeviceIdentity::instance();
 *     me.begin(DeviceType::LIGHT, 0x0102);   // type + firmware version
 *
 *     if (!me.isPaired()) {
 *         // announce and wait; pairing.h drives this
 *     }
 *     ESP_LOGI(TAG, "I am %s (uid 0x%04X)", me.name(), me.uid());
 *
 * =============================================================================
 */

#ifndef DEVICE_IDENTITY_H
#define DEVICE_IDENTITY_H

#include <cstdint>

#include "esp_err.h"

#include "protocol_types.h"

/** Longest device name, including the terminator. */
#define DEVICE_NAME_MAX     32

/**
 * @brief This device's persistent identity. Singleton.
 *
 * Backed by ConfigStore (NVS namespace "smarthome"). Every setter writes
 * through immediately — there is no separate save() to forget, because a
 * device that loses its UID to a power cut has to be re-paired by hand.
 */
class DeviceIdentity {
public:
    static DeviceIdentity& instance();

    DeviceIdentity(const DeviceIdentity&)            = delete;
    DeviceIdentity& operator=(const DeviceIdentity&) = delete;

    /**
     * @brief Load identity from NVS, seeding type and firmware version.
     *
     * @param type          What this firmware image is. Written on first boot
     *                      and re-asserted on every boot, so re-flashing a
     *                      board as a different device type is supported.
     * @param fw_version    Packed BCD-ish version, e.g. 0x0102 for 1.2.
     * @param hw_revision   Board revision, surfaced in announcements.
     * @return ESP_OK, or an NVS error if the store could not be opened.
     */
    esp_err_t begin(DeviceType type, uint16_t fw_version,
                    uint8_t hw_revision = 1);

    /* ─── Identity ─────────────────────────────────────────────────────── */

    /** This device's UID, or UID_BROADCAST if it has never been paired. */
    uint16_t uid() const { return _uid; }

    /** True once a controller has assigned a UID. */
    bool isPaired() const { return uidIsAssignable(_uid); }

    DeviceType type() const { return _type; }
    uint16_t fwVersion() const { return _fw_version; }
    uint8_t hwRevision() const { return _hw_revision; }

    /** User-facing name, e.g. "Kitchen Light". Never returns nullptr. */
    const char* name() const { return _name; }

    /** UID of the room controller owning this device, or UID_NONE. */
    uint16_t roomUid() const { return _room_uid; }

    /** UID of the main controller, or UID_NONE when standalone. */
    uint16_t mainUid() const { return _main_uid; }

    /* ─── Mutation (each writes through to NVS) ────────────────────────── */

    /**
     * @brief Accept a UID assignment from a controller.
     *
     * @return ESP_ERR_INVALID_ARG if @p uid is a reserved value.
     */
    esp_err_t setUid(uint16_t uid);

    /** @brief Set the owning room controller (UID_NONE to detach). */
    esp_err_t setRoomUid(uint16_t room_uid);

    /** @brief Set the main controller (UID_NONE for standalone). */
    esp_err_t setMainUid(uint16_t main_uid);

    /** @brief Rename. Truncated to DEVICE_NAME_MAX-1 characters. */
    esp_err_t setName(const char* name);

    /* ─── Transport preference ─────────────────────────────────────────── */

    /**
     * @brief Bitmask of transports this build can actually use.
     *
     * Set once at boot from whichever radio managers were compiled in and
     * started. Advertised in announcements so a controller never wastes a
     * 3-second fallback slot on a transport this device does not have.
     */
    void setSupportedTransports(uint8_t mask) { _supported = mask; }
    uint8_t supportedTransports() const { return _supported; }

    /** Transport that last reached this device's controller. */
    Transport defaultTransport() const { return _default_transport; }

    /** @brief Remember the transport that last worked. Persisted. */
    esp_err_t setDefaultTransport(Transport t);

    /* ─── Reset ────────────────────────────────────────────────────────── */

    /**
     * @brief Erase UID, name and room/main links; keep type and version.
     *
     * Leaves the device announcing itself as unpaired on the next boot.
     * Does not reboot — the caller decides when.
     */
    esp_err_t factoryReset();

private:
    DeviceIdentity() = default;

    uint16_t   _uid          = UID_BROADCAST;
    DeviceType _type         = DeviceType::UNKNOWN;
    uint16_t   _fw_version   = 0x0100;
    uint8_t    _hw_revision  = 1;
    uint16_t   _room_uid     = UID_NONE;
    uint16_t   _main_uid     = UID_NONE;
    uint8_t    _supported    = 0;
    Transport  _default_transport = Transport::ESPNOW;
    char       _name[DEVICE_NAME_MAX] = {0};
    bool       _ready        = false;
};

#endif /* DEVICE_IDENTITY_H */
