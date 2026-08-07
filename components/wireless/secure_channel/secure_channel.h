/*
 * =============================================================================
 * FILE:        secure_channel.h
 * AUTHOR:      AbedX69
 * VERSION:     1.0.0
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x)
 * =============================================================================
 *
 * Secure Channel — transport-agnostic authenticated encryption for the
 * Message Protocol. Wraps a plaintext frame (e.g. the 32-byte MessagePacket)
 * in AES-256-GCM so the SAME protection applies over ESP-NOW, LoRa and mesh.
 *
 * WHAT IT PROVIDES
 *   - Confidentiality  : payload/command bytes are encrypted (AES-256-GCM).
 *   - Integrity/auth   : 16-byte GCM tag — tampered frames are rejected.
 *   - Anti-replay      : per-sender monotonic counter + reject-old check, so a
 *                        captured frame can't be re-sent to re-trigger an action.
 *   - No nonce reuse   : nonce = device_id(4) || counter(8); the counter is
 *                        persisted to NVS in blocks so it never repeats, even
 *                        across reboots.
 *
 * WIRE FRAME (cleartext header is authenticated as GCM AAD):
 *   ┌──────┬────────────┬─────────────┬───────────────┬──────────┐
 *   │ ver  │ device_id  │  counter    │  ciphertext   │  tag     │
 *   │ 1 B  │   4 B      │   8 B       │  = plain len  │  16 B    │
 *   └──────┴────────────┴─────────────┴───────────────┴──────────┘
 *   For a 32-byte packet: 13 (header) + 32 + 16 = 61 bytes on the wire
 *   (fits ESP-NOW 250 B and LoRa 255 B).
 *
 * KEY MANAGEMENT
 *   A single 256-bit pre-shared network key is provisioned once (setKey) and
 *   stored in NVS. Every node in the home shares it. If enabled() is false
 *   (no key set) the Message Protocol falls back to plaintext with a warning,
 *   so an un-provisioned bring-up unit still talks — set the key to enforce.
 *
 * =============================================================================
 */
#ifndef SECURE_CHANNEL_H
#define SECURE_CHANNEL_H

#include <cstdint>
#include <cstddef>
#include "esp_err.h"

#include "replay_window.h"

class SecureChannel {
public:
    static constexpr size_t KEY_BYTES    = 32;                        // AES-256
    static constexpr size_t TAG_BYTES    = 16;                        // GCM tag
    static constexpr size_t HEADER_BYTES = 13;                        // ver(1)+dev_id(4)+counter(8)
    static constexpr size_t OVERHEAD     = HEADER_BYTES + TAG_BYTES;  // 29
    // Largest plaintext frame. Sized for protocol v2's biggest packet, a
    // full DeviceListPacket (10 + 32*4 = 138 B); 64 would silently fail to
    // encrypt a room controller's inventory push. GCM itself has no such
    // limit — this only bounds the caller's stack buffer.
    static constexpr size_t MAX_PLAIN = 256;
    static constexpr size_t MAX_FRAME = MAX_PLAIN + OVERHEAD;

    static SecureChannel& instance();

    /** Load the key + send-counter from NVS and derive this node's device id
     *  from its WiFi MAC. Safe to call once at startup. */
    esp_err_t begin();

    /** True once a network key is present — encryption is active. */
    bool enabled() const { return _has_key; }

    /**
     * @brief Write the anti-replay marks now.
     *
     * Call before a deliberate reboot, OTA or deep sleep. Writes are otherwise
     * rate limited to spare the flash, which leaves frames from the last few
     * minutes replayable if the power is cut — flushing closes that for the
     * shutdowns the device knows about in advance. Cheap and idempotent: it
     * does nothing when nothing has changed.
     */
    esp_err_t flush();

    /** Provision (and persist) the 256-bit shared network key. */
    esp_err_t setKey(const uint8_t key[KEY_BYTES]);

    /** Wipe the stored key (returns the node to plaintext). */
    esp_err_t clearKey();

    /** Encrypt `plain_len` bytes into `out` (must be >= plain_len + OVERHEAD).
     *  Writes the frame length to *out_len. */
    esp_err_t encrypt(const uint8_t* plain, size_t plain_len, uint8_t* out, size_t* out_len);

    /** Verify + decrypt a wire frame into `plain` (>= in_len - OVERHEAD).
     *  Rejects bad tags and replayed/old counters. Writes plaintext length. */
    esp_err_t decrypt(const uint8_t* in, size_t in_len, uint8_t* plain, size_t* plain_len);

private:
    SecureChannel() = default;
    esp_err_t persistCounterFloor(uint64_t floor);
    esp_err_t persistReplayTable();

    static constexpr uint8_t WIRE_VERSION   = 0x01;
    static constexpr uint64_t COUNTER_BLOCK = 1024;  // NVS write every 1024 msgs

    bool _has_key           = false;
    uint8_t _key[KEY_BYTES] = {0};
    uint32_t _dev_id        = 0;
    uint64_t _send_counter  = 0;  // next counter to use
    uint64_t _counter_floor = 0;  // persisted ceiling; refill when reached

    /* Anti-replay lives in its own class so it can be tested without mbedTLS
     * or NVS in the way. See replay_window.h. */
    ReplayWindow _replay;
};

#endif  // SECURE_CHANNEL_H
