/*
 * =============================================================================
 * FILE:        heartbeat.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x) + host unit tests
 * =============================================================================
 *
 * Protocol v2 — periodic status with duplicate suppression.
 *
 *   HeartbeatSender   on every device. Reports status, and shuts up when it
 *                     has nothing new to say.
 *   HeartbeatMonitor  on a controller. Folds beats into the directory and can
 *                     wake the whole network when a user opens the UI.
 *
 * =============================================================================
 * SUPPRESSION IS DEVICE-SIDE, NOT CONTROLLER-SIDE
 * =============================================================================
 *
 * The design document has the controller count identical heartbeats and then
 * send a SUPPRESS_BEAT telling the device to stop. That works, but it is the
 * wrong way round:
 *
 *   - The device already knows whether its own status changed. Asking a
 *     controller to notice and reply spends two messages to learn something
 *     the device knew before it transmitted.
 *   - The saving that matters is radio time on a battery-powered sensor. A
 *     device that must stay awake to receive its own suppression order has
 *     already spent the power the feature was meant to save.
 *   - It works with no controller present at all, which the standalone room
 *     controller design needs.
 *
 * So the device counts its own identical beats and goes quiet after
 * HEARTBEAT_SUPPRESS_AFTER of them. To stop that silence looking like a
 * failure, the last beat before going quiet carries STATE_SUPPRESSED — the
 * controller learns "deliberately quiet" rather than inferring "dead", and
 * DeviceDirectory::sweepStale() already exempts suppressed devices.
 *
 * Anything that changes the status resumes reporting immediately. A
 * controller can still force the issue with SUPPRESS_BEAT / RESUME_BEAT /
 * WAKE_POLL; those remain in the protocol and are honoured.
 *
 * =============================================================================
 * USAGE — device
 * =============================================================================
 *
 *     HeartbeatSender& hb = HeartbeatSender::instance();
 *     hb.begin();
 *     hb.setStatusProvider([](uint8_t* out, uint8_t max) -> uint8_t {
 *         out[0] = light_is_on ? 1 : 0;
 *         out[1] = brightness;
 *         return 2;
 *     });
 *
 *     // in the main loop:
 *     hb.update();
 *
 *     // when something changes and the user should see it promptly:
 *     hb.notifyChanged();
 *
 * =============================================================================
 */

#ifndef HEARTBEAT_H
#define HEARTBEAT_H

#include <cstdint>
#include <functional>

#include "esp_err.h"

#include "device_directory.h"
#include "protocol.h"
#include "protocol_packet.h"
#include "protocol_types.h"
#include "registry_limits.h"

/* ─── Status provider ────────────────────────────────────────────────────── */

/**
 * @brief Fill @p out with this device's current status.
 *
 * Same payload layout as the device type's STATE_RESPONSE, so a controller
 * parses heartbeats and query replies with one code path.
 *
 * @param out  Buffer of at least @p max bytes.
 * @param max  PROTO_PARAM_MAX.
 * @return Bytes written, 0 for a device with no status worth reporting.
 */
using StatusProviderFn = std::function<uint8_t(uint8_t* out, uint8_t max)>;

/* ─── CRC32 ──────────────────────────────────────────────────────────────── */

/**
 * @brief CRC-32 (IEEE 802.3, reflected, init/final 0xFFFFFFFF).
 *
 * Implemented here rather than pulled from esp_rom so the suppression logic is
 * testable on a host with no ESP-IDF. Suppression compares this against the
 * previous beat; a collision would suppress a device one cycle early, which is
 * harmless and astronomically unlikely at these payload sizes.
 */
uint32_t hbCrc32(const uint8_t* data, uint8_t len);

/* ─── Device side ────────────────────────────────────────────────────────── */

class HeartbeatSender {
public:
    static HeartbeatSender& instance();

    HeartbeatSender(const HeartbeatSender&)            = delete;
    HeartbeatSender& operator=(const HeartbeatSender&) = delete;

    /**
     * @brief Start reporting.
     *
     * Requires DeviceIdentity::begin() and Protocol::begin(). Does nothing
     * while the device is unpaired — an unpaired device is announcing itself
     * instead, and has no controller to report to.
     */
    esp_err_t begin();

    /** @brief Supply the current status. Required before anything is sent. */
    void setStatusProvider(StatusProviderFn fn) { _provider = std::move(fn); }

    /**
     * @brief Send a beat if one is due. Cheap; call it often.
     *
     * @return true if a heartbeat was transmitted.
     */
    bool update();

    /**
     * @brief Report now, whatever the schedule says.
     *
     * Call when something user-visible changes. Resets suppression, so a
     * device that had gone quiet starts reporting again immediately.
     */
    void notifyChanged();

    /* ─── Controller overrides ─────────────────────────────────────────── */

    /** @brief Handle FnCommon::WAKE_POLL — resume and report immediately. */
    void onWakePoll();

    /** @brief Handle FnCommon::SUPPRESS_BEAT — go quiet until told otherwise. */
    void onSuppressCommand();

    /** @brief Handle FnCommon::RESUME_BEAT — start reporting again. */
    void onResumeCommand();

    /* ─── Introspection ────────────────────────────────────────────────── */

    /** True while this device is deliberately silent. */
    bool isSuppressed() const { return _suppressed; }

    /** Consecutive identical beats sent so far. */
    uint8_t identicalCount() const { return _identical; }

    /** Total beats transmitted since begin(). */
    uint32_t sent() const { return _sent; }

    /** @brief Where beats are addressed. Defaults to the room, then the main
     *         controller, then broadcast. */
    uint16_t destination() const;

private:
    HeartbeatSender() = default;

    bool sendBeat(const uint8_t* status, uint8_t len, bool final_before_quiet);

    StatusProviderFn _provider;
    int64_t _last_sent_us = 0;
    uint32_t _last_hash   = 0;
    uint8_t _identical    = 0;
    bool _suppressed      = false;
    bool _forced          = false;
    bool _ready           = false;
    uint32_t _sent        = 0;
};

/* ─── Controller side ────────────────────────────────────────────────────── */

/** Fired for every heartbeat received. */
using HeartbeatObserverFn =
        std::function<void(uint16_t uid, DeviceType type, const uint8_t* status, uint8_t len)>;

class HeartbeatMonitor {
public:
    static HeartbeatMonitor& instance();

    HeartbeatMonitor(const HeartbeatMonitor&)            = delete;
    HeartbeatMonitor& operator=(const HeartbeatMonitor&) = delete;

    esp_err_t begin();

    /**
     * @brief Fold a received heartbeat into the directory.
     *
     * Wire this into Protocol's heartbeat handler.
     */
    void onHeartbeat(const HeartbeatPacket& pkt, Transport via);

    /**
     * @brief Broadcast WAKE_POLL so every device reports at once.
     *
     * Call when a user opens the UI: suppressed devices resume, and the
     * dashboard fills in rather than showing stale state.
     */
    esp_err_t pollAll();

    /** @brief Tell one device to stop reporting. */
    esp_err_t suppress(uint16_t uid);

    /** @brief Tell one device to start reporting again. */
    esp_err_t resume(uint16_t uid);

    /** Heartbeats received since begin(). */
    uint32_t received() const { return _received; }

    /** Devices currently flagged as deliberately quiet. */
    uint16_t suppressedCount() const;

    void setObserver(HeartbeatObserverFn fn) { _observer = std::move(fn); }

private:
    HeartbeatMonitor() = default;

    HeartbeatObserverFn _observer;
    uint32_t _received = 0;
    bool _ready        = false;
};

#endif /* HEARTBEAT_H */
