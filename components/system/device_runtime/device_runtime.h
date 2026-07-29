/*
 * =============================================================================
 * FILE:        device_runtime.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x) + host unit tests
 * =============================================================================
 *
 * Protocol v2 — the common half of every device firmware.
 *
 * Before this existed, each of the six device mains carried its own copy of
 * the same 250 lines: NVS init, ESP-NOW bring-up, transport registration,
 * protocol wiring, and a switch handling PING / IDENTIFY / REBOOT /
 * FACTORY_RESET. Six copies meant six places for a fix to be applied five
 * times, and they had already drifted.
 *
 * A device firmware now supplies only what makes it that device:
 *
 *     its type, a command handler, and a status provider.
 *
 * =============================================================================
 * WHAT THE RUNTIME OWNS
 * =============================================================================
 *
 *   - NVS, ConfigStore, DeviceIdentity
 *   - ESP-NOW init and its registration as a Protocol transport
 *   - Announcing while unpaired, and accepting a UID (PairingAgent)
 *   - Periodic status with suppression (HeartbeatSender)
 *   - Every universal function code (FnCommon), so a device never implements
 *     PING or FACTORY_RESET again
 *   - Replying to QUERY_STATE from the device's own status provider
 *
 * The device handler is called only for function codes specific to its type,
 * which is why a smart light's handler is a dozen lines.
 *
 * =============================================================================
 * USAGE
 * =============================================================================
 *
 *     static AckStatus onCommand(uint16_t, DeviceType, uint8_t fn,
 *                                const uint8_t* p, uint8_t len) {
 *         switch (static_cast<FnLight>(fn)) {
 *             case FnLight::ON:  setLight(true);  return AckStatus::OK;
 *             case FnLight::OFF: setLight(false); return AckStatus::OK;
 *             default: return AckStatus::UNKNOWN_FN;
 *         }
 *     }
 *
 *     static uint8_t status(uint8_t* out, uint8_t max) {
 *         out[0] = is_on; out[1] = level;
 *         return 2;
 *     }
 *
 *     extern "C" void app_main(void) {
 *         DeviceRuntimeConfig cfg;
 *         cfg.type      = DeviceType::LIGHT;
 *         cfg.on_command = onCommand;
 *         cfg.status     = status;
 *         DeviceRuntime::instance().begin(cfg);
 *
 *         while (true) {
 *             DeviceRuntime::instance().tick();
 *             vTaskDelay(pdMS_TO_TICKS(50));
 *         }
 *     }
 *
 * =============================================================================
 */

#ifndef DEVICE_RUNTIME_H
#define DEVICE_RUNTIME_H

#include <cstdint>
#include <functional>

#include "esp_err.h"

/*
 * Whether to compile the ESP-NOW transport in. On by default for a real
 * device; the host tests define it to 0 and register a fake transport
 * instead, which is what lets the dispatch logic be unit-tested at all.
 */
#ifndef DEVICE_RUNTIME_HAS_ESPNOW
#define DEVICE_RUNTIME_HAS_ESPNOW 1
#endif

#include "device_identity.h"
#include "heartbeat.h"
#include "pairing.h"
#include "protocol.h"
#include "protocol_types.h"

/* ─── Hooks ──────────────────────────────────────────────────────────────── */

/**
 * @brief Handle a function code specific to this device's type.
 *
 * Universal codes never reach here — the runtime has already dealt with them.
 * Return AckStatus::UNKNOWN_FN for anything unrecognised so the sender learns
 * the difference between "refused" and "not supported".
 */
using DeviceCommandFn = std::function<AckStatus(uint16_t src_uid, uint8_t function_code,
                                                const uint8_t* params, uint8_t len)>;

/**
 * @brief Fill @p out with this device's current state.
 *
 * Used for both heartbeats and QUERY_STATE replies, so a controller parses one
 * layout. Must match the STATE_RESPONSE shape documented for the device type
 * in protocol_types.h.
 */
using DeviceStatusFn = std::function<uint8_t(uint8_t* out, uint8_t max)>;

/** Called when the device is asked to identify itself (blink, beep). */
using DeviceIdentifyFn = std::function<void()>;

/** Called just before a reboot or factory reset, to park hardware safely. */
using DeviceShutdownFn = std::function<void()>;

/* ─── Configuration ──────────────────────────────────────────────────────── */

struct DeviceRuntimeConfig {
    DeviceType type     = DeviceType::UNKNOWN;
    uint16_t fw_version = 0x0200;  ///< 0x0200 == 2.0
    uint8_t hw_revision = 1;

    DeviceCommandFn on_command;
    DeviceStatusFn status;
    DeviceIdentifyFn on_identify;  ///< Optional
    DeviceShutdownFn on_shutdown;  ///< Optional

    /**
     * Start ESP-NOW and register it as a transport.
     *
     * Off for the host tests, which register a fake transport instead. On for
     * every real device.
     */
    bool start_espnow = true;
};

/* ─── Runtime ────────────────────────────────────────────────────────────── */

class DeviceRuntime {
public:
    static DeviceRuntime& instance();

    DeviceRuntime(const DeviceRuntime&)            = delete;
    DeviceRuntime& operator=(const DeviceRuntime&) = delete;

    /**
     * @brief Bring up everything a device needs.
     *
     * Initialises NVS, identity, the protocol, ESP-NOW, pairing and the
     * heartbeat, in that order, and wires them together.
     *
     * @retval ESP_OK
     * @retval ESP_ERR_INVALID_ARG  No type, no command handler, or no status
     *                              provider — all three are required.
     */
    esp_err_t begin(const DeviceRuntimeConfig& cfg);

    /**
     * @brief Periodic work: announce if unpaired, heartbeat if due.
     *
     * Cheap. Call it from the main loop every few tens of milliseconds.
     */
    void tick();

    /**
     * @brief Report that something changed, so the heartbeat goes out now.
     *
     * Call after any local action a controller should see promptly — a button
     * press, a physical switch, a sensor crossing a threshold.
     */
    void notifyStateChanged();

    /** @brief Feed a raw frame in from a transport. */
    esp_err_t ingest(const uint8_t* data, size_t len, Transport via, const uint8_t* link_addr);

    /** True once begin() has succeeded. */
    bool ready() const { return _ready; }

    /** This device's UID, or UID_BROADCAST while unpaired. */
    uint16_t uid() const { return DeviceIdentity::instance().uid(); }

    /** True while the device is announcing itself, waiting to be paired. */
    bool isSeekingPairing() const { return PairingAgent::instance().isSeeking(); }

    /**
     * @brief True if a REBOOT or FACTORY_RESET has been accepted.
     *
     * The runtime does not reset inside the receive path: the ACK has not been
     * transmitted at that point, and resetting would leave the sender waiting
     * out its entire fallback chain for a reply that was never sent. The main
     * loop checks this and reboots once the reply is on its way:
     *
     *     if (DeviceRuntime::instance().rebootPending()) {
     *         vTaskDelay(pdMS_TO_TICKS(500));
     *         esp_restart();
     *     }
     */
    bool rebootPending() const { return _reboot_pending; }

private:
    DeviceRuntime() = default;

    AckStatus dispatch(uint16_t src_uid, DeviceType type, uint8_t function_code,
                       const uint8_t* params, uint8_t len);
    AckStatus handleCommon(uint16_t src_uid, uint8_t function_code, const uint8_t* params,
                           uint8_t len);

    DeviceRuntimeConfig _cfg;
    bool _ready          = false;
    bool _reboot_pending = false;
};

#endif /* DEVICE_RUNTIME_H */
