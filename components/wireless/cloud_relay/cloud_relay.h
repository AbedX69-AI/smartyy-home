/*
 * =============================================================================
 * FILE:        cloud_relay.h
 * COMPONENT:   cloud_relay
 * DESCRIPTION: Pulls queued commands from the cloud and hands them to the
 *              protocol. The missing half of remote control.
 * =============================================================================
 *
 * !! NOT COMPILE-VERIFIED !!
 * No ESP-IDF toolchain here. The parsing — which is the part with rules — was
 * kept free of ESP-IDF so it could be tested on the host; see
 * cloud_relay_parse.h and tests/host/test_cloud_relay.cpp. What is left in the
 * .cpp is HTTP plumbing.
 *
 * THE PROBLEM IT SOLVES
 * ---------------------
 * The phone app queues a command with the cloud when it is away from home.
 * Nothing ever collected it: devices are on ESP-NOW with no IP stack, and the
 * cloud's per-device endpoint assumed each one would poll for itself. So
 * "control away from home" returned success and did nothing.
 *
 * The controller is the only node with WiFi, so it is the gateway. It
 * authenticates once with its own device key and drains the queue for the
 * whole house, then relays each command over the protocol.
 *
 * WHY POLLING
 * -----------
 * A long-lived socket to the cloud would be lower latency and is what a
 * product would want. Polling is chosen here because it is stateless, survives
 * an AP reboot without reconnect logic, and cannot wedge in a half-open state
 * that only a watchdog notices. Ten seconds is well inside what feels instant
 * for "turn the porch light on while I am out".
 *
 * SECURITY
 * --------
 * HTTPS only, certificate-verified, for the same reason as OTA: an attacker
 * who can answer this poll can operate the house.
 * =============================================================================
 */

#ifndef CLOUD_RELAY_H
#define CLOUD_RELAY_H

#include <cstdint>

#include "cloud_relay_parse.h"
#include "esp_err.h"

/** How often the gateway asks the cloud for queued commands. */
#define CLOUD_RELAY_POLL_MS 10000

/** Give up on a poll after this long rather than blocking the caller. */
#define CLOUD_RELAY_TIMEOUT_MS 8000

/** Longest response accepted. A batch is capped server-side at 64 commands. */
#define CLOUD_RELAY_MAX_BODY 8192

/**
 * @brief Called for each command pulled from the cloud.
 *
 * @return true if it was delivered, false otherwise. The result is reported
 *         back so a failing relay shows up somewhere rather than vanishing.
 */
using CloudRelayDispatchFn = bool (*)(const RelayCommand& command);

class CloudRelay {
public:
    static CloudRelay& instance();

    CloudRelay(const CloudRelay&)            = delete;
    CloudRelay& operator=(const CloudRelay&) = delete;

    /**
     * @brief Configure the relay. Does not start polling.
     *
     * @param base_url    Cloud API root. Must be https://.
     * @param device_uid  This controller's cloud UID (not its protocol UID).
     * @param device_key  Its cloud device key, from provisioning.
     * @param dispatch    Called for each command received.
     *
     * @retval ESP_ERR_INVALID_ARG  Non-HTTPS URL, or a missing argument.
     */
    esp_err_t begin(const char* base_url, const char* device_uid, const char* device_key,
                    CloudRelayDispatchFn dispatch);

    /**
     * @brief Poll if it is time to. Safe to call from the main loop.
     * @return Commands dispatched this call.
     */
    uint8_t update();

    /** @brief Poll right now, ignoring the interval. */
    uint8_t pollNow();

    bool isReady() const { return _ready; }

    /** @brief True while the last poll succeeded. */
    bool isConnected() const { return _connected; }

    uint32_t polls() const { return _polls; }
    uint32_t relayed() const { return _relayed; }
    uint32_t failures() const { return _failures; }

private:
    CloudRelay() = default;

    /** @brief Report outcomes so a broken relay is visible in the cloud log. */
    void acknowledge(const RelayCommand* commands, const bool* results, uint8_t count);

    bool _ready        = false;
    bool _connected    = false;
    int64_t _last_us   = 0;
    uint32_t _polls    = 0;
    uint32_t _relayed  = 0;
    uint32_t _failures = 0;

    char _base_url[128]            = {0};
    char _uid[40]                  = {0};
    char _key[80]                  = {0};
    CloudRelayDispatchFn _dispatch = nullptr;
};

#endif /* CLOUD_RELAY_H */
