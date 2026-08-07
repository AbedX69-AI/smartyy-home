#pragma once
/*
 * Host-test stub of components/wireless/secure_channel/secure_channel.h.
 *
 * The real implementation needs mbedTLS and NVS. Pulling those into the host
 * build would test mbedTLS rather than our framing, so the stub instead
 * models an *unprovisioned* node: enabled() is false, so both the v1 and v2
 * protocols take their plaintext path and the tests assert on real wire bytes.
 *
 * test_secure_set_enabled(true) flips it on so the encrypt/decrypt branch can
 * be exercised; the "cipher" is a byte-reversible XOR, which is enough to
 * prove the protocol wraps and unwraps in the right order without pretending
 * to be cryptography.
 */
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esp_err.h"

class SecureChannel {
public:
    static constexpr size_t KEY_BYTES    = 32;
    static constexpr size_t TAG_BYTES    = 16;
    static constexpr size_t HEADER_BYTES = 13;
    static constexpr size_t OVERHEAD     = HEADER_BYTES + TAG_BYTES;
    static constexpr size_t MAX_PLAIN    = 256;
    static constexpr size_t MAX_FRAME    = MAX_PLAIN + OVERHEAD;

    static SecureChannel& instance() {
        static SecureChannel inst;
        return inst;
    }

    esp_err_t begin() { return ESP_OK; }
    bool enabled() const { return _enabled; }

    esp_err_t setKey(const uint8_t[KEY_BYTES]) {
        _enabled = true;
        return ESP_OK;
    }
    esp_err_t clearKey() {
        _enabled = false;
        return ESP_OK;
    }

    /** Fake AEAD: OVERHEAD marker bytes, then the payload XORed with 0x5A. */
    /**
     * @brief Stub of the real flush(): counts calls instead of writing NVS.
     *
     * The real one writes the anti-replay marks so a deliberate reboot does
     * not leave the last few minutes of frames replayable. What matters at
     * this level is only that the shutdown path calls it, which is what
     * test_secure_flush_count() lets a test assert.
     */
    esp_err_t flush() {
        _flushes++;
        return ESP_OK;
    }

    int flushes() const { return _flushes; }
    void resetFlushes() { _flushes = 0; }

    esp_err_t encrypt(const uint8_t* plain, size_t plain_len, uint8_t* out, size_t* out_len) {
        if (!_enabled)
            return ESP_ERR_INVALID_STATE;
        if (plain_len > MAX_PLAIN)
            return ESP_ERR_INVALID_SIZE;
        std::memset(out, 0xC5, OVERHEAD);
        for (size_t i = 0; i < plain_len; i++) {
            out[OVERHEAD + i] = static_cast<uint8_t>(plain[i] ^ 0x5A);
        }
        *out_len = plain_len + OVERHEAD;
        return ESP_OK;
    }

    esp_err_t decrypt(const uint8_t* in, size_t in_len, uint8_t* plain, size_t* plain_len) {
        if (!_enabled)
            return ESP_ERR_INVALID_STATE;
        if (in_len < OVERHEAD)
            return ESP_ERR_INVALID_SIZE;
        for (size_t i = 0; i < OVERHEAD; i++) {
            if (in[i] != 0xC5)
                return ESP_FAIL; /* bad "tag" */
        }
        const size_t n = in_len - OVERHEAD;
        for (size_t i = 0; i < n; i++) {
            plain[i] = static_cast<uint8_t>(in[OVERHEAD + i] ^ 0x5A);
        }
        *plain_len = n;
        return ESP_OK;
    }

private:
    int _flushes    = 0;
    SecureChannel() = default;
    bool _enabled   = false;
};

/** Turn the fake channel on or off from a test. */
inline void test_secure_set_enabled(bool on) {
    static const uint8_t key[SecureChannel::KEY_BYTES] = {0};
    if (on) {
        SecureChannel::instance().setKey(key);
    } else {
        SecureChannel::instance().clearKey();
    }
}
