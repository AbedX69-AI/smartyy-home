/*
 * =============================================================================
 * FILE:        auto_pair.h
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x)
 * =============================================================================
 * 
 * Auto Pair — Zero-config device onboarding.
 * 
 * Like opening AirPods near an iPhone. Power on a new device,
 * the controller sees it instantly and offers to pair.
 * 
 * =============================================================================
 * BEGINNER'S GUIDE: HOW PAIRING WORKS
 * =============================================================================
 * 
 * STEP 1: New device powers on (unpaired)
 * 
 *     New Light                    Controller
 *     ┌──────────┐                ┌──────────┐
 *     │ "I'm new │── PAIR_REQ ──→│ "New      │
 *     │  pair me"│  (broadcast)   │  device!" │
 *     │          │                │           │
 *     │          │                │  [Accept] │ ← user taps
 *     │          │                │  [Reject] │
 *     └──────────┘                └──────────┘
 * 
 * STEP 2: User accepts on controller
 * 
 *     New Light                    Controller
 *     ┌──────────┐                ┌──────────┐
 *     │          │← PAIR_ACCEPT ──│ "Welcome, │
 *     │ "Paired!"│   (unicast)    │  Kitchen  │
 *     │  saves   │                │  Light!"  │
 *     │  to NVS  │                │           │
 *     └──────────┘                └──────────┘
 * 
 * STEP 3: From now on, device is part of the network
 * 
 *     Kitchen Light                Controller
 *     ┌──────────┐                ┌──────────┐
 *     │ Normal   │← commands ────→│ Full      │
 *     │ operation│── heartbeats ─→│ control   │
 *     └──────────┘                └──────────┘
 * 
 * 
 * PAIRING STATES:
 * 
 *     UNPAIRED → REQUESTING → PAIRED
 *                     ↓
 *                  REJECTED (retry after timeout)
 * 
 * LED FEEDBACK:
 *   - Fast blink (200ms): searching / requesting
 *   - Slow blink (1s):    waiting for acceptance
 *   - Solid ON (2s):      paired successfully
 *   - Triple blink:       rejected
 * 
 * =============================================================================
 * USAGE (on a new device)
 * =============================================================================
 * 
 *     AutoPair& pair = AutoPair::instance();
 *     pair.begin(DeviceRole::LIGHT, "Kitchen Light");
 * 
 *     // If already paired (stored in NVS), returns true immediately
 *     if (pair.isPaired()) {
 *         // Normal operation — pair.getControllerMAC() has the hub
 *     } else {
 *         // Will broadcast PAIR_REQUEST until accepted
 *         // Call pair.update() periodically
 *     }
 * 
 * USAGE (on the controller)
 * =============================================================================
 * 
 *     AutoPair& pair = AutoPair::instance();
 *     pair.beginAsController();
 *     pair.setPairRequestCallback(onNewDevice);
 * 
 *     // When callback fires, show UI popup
 *     // Call pair.acceptDevice(mac) or pair.rejectDevice(mac)
 * 
 * =============================================================================
 */

#ifndef AUTO_PAIR_H
#define AUTO_PAIR_H

#include <cstdint>
#include <cstring>
#include <functional>

#include "esp_err.h"
#include "esp_log.h"

/* Re-use existing ecosystem types */
#include "device_registry.h"
#include "message_protocol.h"
#include "config_store.h"

/* ─── Pairing State ──────────────────────────────────────────────────────── */

enum class PairState : uint8_t {
    UNPAIRED,       ///< No controller known, will start requesting
    REQUESTING,     ///< Broadcasting PAIR_REQUEST
    WAITING,        ///< Request sent, waiting for accept/reject
    PAIRED,         ///< Successfully paired with controller
    REJECTED,       ///< Controller rejected, will retry after timeout
};

/* ─── Pair Request Info (passed to controller callback) ──────────────────── */

struct PairRequestInfo {
    uint8_t     mac[6];
    DeviceRole  role;
    char        name[DEVICE_NAME_LEN];
    uint16_t    fw_version;
};

/* ─── Callbacks ──────────────────────────────────────────────────────────── */

/** Controller callback: new device wants to pair */
using PairRequestCb = std::function<void(const PairRequestInfo* info)>;

/** Device callback: pairing result */
using PairResultCb = std::function<void(bool accepted)>;

/** LED feedback callback: called with blink pattern */
enum class PairLED : uint8_t {
    FAST_BLINK,     ///< Searching/requesting
    SLOW_BLINK,     ///< Waiting for acceptance
    SOLID_ON,       ///< Paired!
    TRIPLE_BLINK,   ///< Rejected
    OFF,            ///< Idle
};
using PairLEDCb = std::function<void(PairLED pattern)>;

/* ─── Main Class ─────────────────────────────────────────────────────────── */

class AutoPair {
public:
    static AutoPair& instance();
    AutoPair(const AutoPair&) = delete;
    AutoPair& operator=(const AutoPair&) = delete;

    /* ─── Device Side ──────────────────────────────────────────────── */

    /**
     * @brief Start as a device seeking a controller.
     * 
     * Checks NVS for existing pairing. If paired, goes straight
     * to PAIRED state. Otherwise starts broadcasting PAIR_REQUEST.
     */
    esp_err_t begin(DeviceRole role, const char* name);

    /** @brief Check if already paired */
    bool isPaired() const;

    /** @brief Get paired controller's MAC (only valid if paired) */
    const uint8_t* getControllerMAC() const;

    /** @brief Get current pairing state */
    PairState getState() const;

    /**
     * @brief Call periodically (e.g., every 500ms) to drive pairing.
     * Handles request broadcasts, timeouts, retries.
     */
    void update();

    /** @brief Forget pairing (unpair, erase from NVS) */
    void unpair();

    void setPairResultCallback(PairResultCb cb);
    void setLEDCallback(PairLEDCb cb);

    /* ─── Controller Side ──────────────────────────────────────────── */

    /** @brief Start as the controller that accepts pair requests */
    esp_err_t beginAsController();

    /** @brief Accept a device's pair request */
    esp_err_t acceptDevice(const uint8_t mac[6]);

    /** @brief Reject a device's pair request */
    esp_err_t rejectDevice(const uint8_t mac[6]);

    void setPairRequestCallback(PairRequestCb cb);

    /* ─── Message Processing ───────────────────────────────────────── */

    /**
     * @brief Process incoming pairing messages.
     * Called from the message protocol's command handler.
     */
    void processPairMessage(CmdId cmd, const uint8_t* payload,
                             uint8_t len, const uint8_t src_mac[6]);

    /* ─── Pending Requests (controller side) ───────────────────────── */

    /** @brief Get count of pending pair requests */
    uint8_t getPendingCount() const;

    /** @brief Get pending request by index */
    const PairRequestInfo* getPending(uint8_t index) const;

private:
    AutoPair();
    ~AutoPair() = default;

    void loadPairing();
    void savePairing();
    void sendPairRequest();
    void sendPairResponse(const uint8_t dst_mac[6], bool accept);

    /* State */
    bool            _is_controller;
    PairState       _state;
    DeviceRole      _role;
    char            _name[DEVICE_NAME_LEN];
    uint8_t         _controller_mac[6];
    int64_t         _last_request_us;
    uint8_t         _retry_count;

    /* Controller: pending requests */
    static const uint8_t MAX_PENDING = 8;
    PairRequestInfo _pending[MAX_PENDING];
    uint8_t         _pending_count;

    /* Callbacks */
    PairRequestCb   _request_cb;
    PairResultCb    _result_cb;
    PairLEDCb       _led_cb;
};

#endif // AUTO_PAIR_H
