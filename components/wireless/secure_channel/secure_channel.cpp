/*
 * secure_channel.cpp — AES-256-GCM authenticated encryption for the v2 protocol.
 * See secure_channel.h for the design and wire format.
 */
#include "secure_channel.h"

#include <cstring>
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "mbedtls/gcm.h"
#include "nvs_flash.h"
#include "nvs.h"

static const char* TAG = "sec_chan";

static constexpr char NVS_NS[]      = "secchan";
static constexpr char NVS_KEY[]     = "netkey";
static constexpr char NVS_COUNTER[] = "sendctr";

SecureChannel& SecureChannel::instance() {
    static SecureChannel inst;
    return inst;
}

esp_err_t SecureChannel::begin() {
    // Device id: low 4 bytes of the WiFi STA MAC (stable per unit).
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    _dev_id = ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) | ((uint32_t)mac[4] << 8) |
              (uint32_t)mac[5];

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (err == ESP_OK) {
        size_t klen = KEY_BYTES;
        if (nvs_get_blob(h, NVS_KEY, _key, &klen) == ESP_OK && klen == KEY_BYTES) {
            _has_key = true;
        }
        uint64_t stored_floor = 0;
        if (nvs_get_u64(h, NVS_COUNTER, &stored_floor) == ESP_OK) {
            // Resume ABOVE the last persisted floor so counters never repeat.
            _send_counter  = stored_floor;
            _counter_floor = stored_floor;
        }

        /*
         * Restore who we have heard from and how far they had counted. Without
         * this the first frame from every sender after a power cut is admitted
         * whatever its counter, so a frame captured days earlier replays: cut
         * the power, resend the unlock.
         */
        uint8_t blob[ReplayWindow::BLOB_BYTES];
        size_t blob_len = sizeof(blob);
        if (nvs_get_blob(h, NVS_REPLAY, blob, &blob_len) == ESP_OK) {
            if (_replay.deserialise(blob, blob_len)) {
                ESP_LOGI(TAG, "Replay marks restored for %u sender(s)",
                         (unsigned)_replay.tracked());
            } else {
                /* A blob we cannot read is not worth guessing at; starting
                 * with no marks is where we would have been anyway. */
                ESP_LOGW(TAG, "Replay marks unreadable; starting fresh");
            }
        }
        nvs_close(h);
    }

    if (_has_key) {
        // Reserve the next block up front (survives an unclean reboot).
        persistCounterFloor(_send_counter + COUNTER_BLOCK);
        ESP_LOGI(TAG, "Secure channel ENABLED (dev_id=%08lx, counter=%llu)", (unsigned long)_dev_id,
                 (unsigned long long)_send_counter);
    } else {
        ESP_LOGW(TAG,
                 "No network key provisioned — traffic will be PLAINTEXT. "
                 "Call setKey() to enable encryption.");
    }
    return ESP_OK;
}

esp_err_t SecureChannel::persistReplayTable() {
    uint8_t blob[ReplayWindow::BLOB_BYTES];
    const size_t n = _replay.serialise(blob, sizeof(blob));
    if (n == 0) {
        return ESP_ERR_INVALID_SIZE;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK)
        return err;
    err = nvs_set_blob(h, NVS_REPLAY, blob, n);
    if (err == ESP_OK)
        err = nvs_commit(h);
    nvs_close(h);

    if (err == ESP_OK) {
        _replay.markPersisted(esp_timer_get_time());
    }
    return err;
}

esp_err_t SecureChannel::flush() {
    /* Called before a deliberate reboot, OTA or deep sleep. The interval
     * exists to spare the flash, not to delay a write we know is the last. */
    if (!_replay.isDirty())
        return ESP_OK;
    return persistReplayTable();
}

esp_err_t SecureChannel::persistCounterFloor(uint64_t floor) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK)
        return err;
    err = nvs_set_u64(h, NVS_COUNTER, floor);
    if (err == ESP_OK)
        err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK)
        _counter_floor = floor;
    return err;
}

esp_err_t SecureChannel::setKey(const uint8_t key[KEY_BYTES]) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK)
        return err;
    err = nvs_set_blob(h, NVS_KEY, key, KEY_BYTES);
    if (err == ESP_OK)
        err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) {
        memcpy(_key, key, KEY_BYTES);
        _has_key = true;
        // Make sure a counter floor exists for the freshly-keyed node.
        persistCounterFloor(_send_counter + COUNTER_BLOCK);
        ESP_LOGI(TAG, "Network key provisioned; encryption enabled.");
    }
    return err;
}

esp_err_t SecureChannel::clearKey() {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK)
        return err;
    nvs_erase_key(h, NVS_KEY);
    nvs_commit(h);
    nvs_close(h);
    memset(_key, 0, KEY_BYTES);
    _has_key = false;
    ESP_LOGW(TAG, "Network key cleared — traffic is now plaintext.");
    return ESP_OK;
}

// Build the 12-byte GCM nonce: dev_id(4, big-endian) || counter(8, big-endian).
static void build_nonce(uint8_t nonce[12], uint32_t dev_id, uint64_t counter) {
    nonce[0] = (dev_id >> 24) & 0xFF;
    nonce[1] = (dev_id >> 16) & 0xFF;
    nonce[2] = (dev_id >> 8) & 0xFF;
    nonce[3] = dev_id & 0xFF;
    for (int i = 0; i < 8; ++i)
        nonce[4 + i] = (counter >> (56 - 8 * i)) & 0xFF;
}

esp_err_t SecureChannel::encrypt(const uint8_t* plain, size_t plain_len, uint8_t* out,
                                 size_t* out_len) {
    if (!_has_key)
        return ESP_ERR_INVALID_STATE;
    if (!plain || !out || !out_len || plain_len == 0 || plain_len > MAX_PLAIN)
        return ESP_ERR_INVALID_ARG;

    // Claim a counter; refill the persisted floor before we cross it.
    uint64_t counter = _send_counter++;
    if (_send_counter >= _counter_floor) {
        persistCounterFloor(_send_counter + COUNTER_BLOCK);
    }

    // Cleartext, authenticated header.
    out[0] = WIRE_VERSION;
    out[1] = (_dev_id >> 24) & 0xFF;
    out[2] = (_dev_id >> 16) & 0xFF;
    out[3] = (_dev_id >> 8) & 0xFF;
    out[4] = _dev_id & 0xFF;
    for (int i = 0; i < 8; ++i)
        out[5 + i] = (counter >> (56 - 8 * i)) & 0xFF;

    uint8_t nonce[12];
    build_nonce(nonce, _dev_id, counter);

    uint8_t* ciphertext = out + HEADER_BYTES;
    uint8_t* tag        = out + HEADER_BYTES + plain_len;

    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    int rc = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, _key, KEY_BYTES * 8);
    if (rc == 0) {
        rc = mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, plain_len, nonce, sizeof(nonce),
                                       out, HEADER_BYTES,  // AAD = header
                                       plain, ciphertext, TAG_BYTES, tag);
    }
    mbedtls_gcm_free(&ctx);
    if (rc != 0) {
        ESP_LOGE(TAG, "GCM encrypt failed: -0x%04x", -rc);
        return ESP_FAIL;
    }
    *out_len = HEADER_BYTES + plain_len + TAG_BYTES;
    return ESP_OK;
}

esp_err_t SecureChannel::decrypt(const uint8_t* in, size_t in_len, uint8_t* plain,
                                 size_t* plain_len) {
    if (!_has_key)
        return ESP_ERR_INVALID_STATE;
    if (!in || !plain || !plain_len || in_len <= OVERHEAD || in_len > MAX_FRAME)
        return ESP_ERR_INVALID_ARG;
    if (in[0] != WIRE_VERSION)
        return ESP_ERR_INVALID_VERSION;

    uint32_t dev_id  = ((uint32_t)in[1] << 24) | ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 8) |
                       (uint32_t)in[4];
    uint64_t counter = 0;
    for (int i = 0; i < 8; ++i)
        counter = (counter << 8) | in[5 + i];

    size_t ct_len             = in_len - OVERHEAD;
    const uint8_t* ciphertext = in + HEADER_BYTES;
    const uint8_t* tag        = in + HEADER_BYTES + ct_len;

    uint8_t nonce[12];
    build_nonce(nonce, dev_id, counter);

    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    int rc = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, _key, KEY_BYTES * 8);
    if (rc == 0) {
        rc = mbedtls_gcm_auth_decrypt(&ctx, ct_len, nonce, sizeof(nonce), in,
                                      HEADER_BYTES,  // AAD = header
                                      tag, TAG_BYTES, ciphertext, plain);
    }
    mbedtls_gcm_free(&ctx);
    if (rc != 0) {
        // Bad tag == forged/corrupted/wrong-key frame. Drop quietly.
        ESP_LOGW(TAG, "GCM auth failed (dropped) from dev %08lx", (unsigned long)dev_id);
        return ESP_ERR_INVALID_MAC;
    }

    // Only after authentication do we trust dev_id/counter enough for replay check.
    const bool admitted = _replay.admit(dev_id, counter);
    /*
     * Write the marks at most once per interval, and only when something has
     * changed — so a quiet network costs no writes at all, and a flood of
     * replays, which change nothing, cannot be used to wear the flash out.
     */
    if (_replay.shouldPersist(esp_timer_get_time())) {
        persistReplayTable();
    }
    if (!admitted) {
        ESP_LOGW(TAG, "Replay/stale frame dropped (dev %08lx, ctr %llu)", (unsigned long)dev_id,
                 (unsigned long long)counter);
        return ESP_ERR_INVALID_STATE;
    }

    *plain_len = ct_len;
    return ESP_OK;
}

// Simple monotonic anti-replay: accept only counters strictly greater than the
// highest seen from that sender. (A sliding-window bitmap could allow limited
// reordering; strict-increasing is safe and adequate for command traffic.)
