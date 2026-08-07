/*
 * =============================================================================
 * FILE:        device_runtime.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — the common half of every device firmware.
 *
 * =============================================================================
 */

#include "device_runtime.h"

#include <cstring>

#include "esp_log.h"

#include "config_store.h"
#include "secure_channel.h"

#if DEVICE_RUNTIME_HAS_ESPNOW
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#endif

static const char* TAG = "runtime";

/* ═══════════════════════════════════════════════════════════════════════════
 * ESP-NOW transport
 *
 * Six device mains each carried a copy of this. It is identical in all of
 * them, so it lives here once.
 * ═══════════════════════════════════════════════════════════════════════════ */

#if DEVICE_RUNTIME_HAS_ESPNOW

static const uint8_t BROADCAST_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static void espnowReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    if (data == nullptr || len <= 0) {
        return;
    }
    const uint8_t* src = (info != nullptr) ? info->src_addr : nullptr;
    DeviceRuntime::instance().ingest(data, static_cast<size_t>(len), Transport::ESPNOW, src);
}

static esp_err_t espnowBroadcast(const uint8_t* data, size_t len) {
    if (len > ESP_NOW_MAX_DATA_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }
    return esp_now_send(BROADCAST_MAC, data, len);
}

static esp_err_t espnowUnicast(const uint8_t* link_addr, const uint8_t* data, size_t len) {
    if (len > ESP_NOW_MAX_DATA_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (link_addr == nullptr) {
        return espnowBroadcast(data, len);
    }

    /*
     * ESP-NOW refuses to send to a peer it does not know, and peers are lost
     * on reboot. Adding on demand keeps the peer table to devices actually
     * being talked to, rather than every device ever heard from.
     */
    if (!esp_now_is_peer_exist(link_addr)) {
        esp_now_peer_info_t peer = {};
        std::memcpy(peer.peer_addr, link_addr, 6);
        peer.channel        = 0;     /* current channel */
        peer.encrypt        = false; /* our own AES-GCM sits above this layer */
        const esp_err_t err = esp_now_add_peer(&peer);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "could not add esp-now peer: %s", esp_err_to_name(err));
            return espnowBroadcast(data, len);
        }
    }
    return esp_now_send(link_addr, data, len);
}

static esp_err_t startEspNow() {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wcfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    const esp_err_t err = esp_now_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_now_init failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_ERROR_CHECK(esp_now_register_recv_cb(espnowReceive));

    /* The broadcast address must be a registered peer to transmit to it. */
    esp_now_peer_info_t bcast = {};
    std::memcpy(bcast.peer_addr, BROADCAST_MAC, 6);
    bcast.channel = 0;
    bcast.encrypt = false;
    esp_now_add_peer(&bcast);

    Protocol::instance().registerTransport(Transport::ESPNOW, espnowBroadcast, espnowUnicast);
    DeviceIdentity::instance().setSupportedTransports(TRANSPORT_MASK_ESPNOW);

    ESP_LOGI(TAG, "esp-now up");
    return ESP_OK;
}

#endif /* DEVICE_RUNTIME_HAS_ESPNOW */

/* ═══════════════════════════════════════════════════════════════════════════
 * Runtime
 * ═══════════════════════════════════════════════════════════════════════════ */

DeviceRuntime& DeviceRuntime::instance() {
    static DeviceRuntime inst;
    return inst;
}

esp_err_t DeviceRuntime::begin(const DeviceRuntimeConfig& cfg) {
    if (cfg.type == DeviceType::UNKNOWN || !cfg.on_command || !cfg.status) {
        ESP_LOGE(TAG, "type, command handler and status provider are all required");
        return ESP_ERR_INVALID_ARG;
    }
    _cfg = cfg;

#if DEVICE_RUNTIME_HAS_ESPNOW
    /* NVS underpins identity, config and the WiFi driver, so it goes first. */
    esp_err_t nvs = nvs_flash_init();
    if (nvs == ESP_ERR_NVS_NO_FREE_PAGES || nvs == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs);
#endif

    ConfigStore::instance().begin();

    DeviceIdentity& me = DeviceIdentity::instance();
    esp_err_t err      = me.begin(cfg.type, cfg.fw_version, cfg.hw_revision);
    if (err != ESP_OK) {
        return err;
    }

    err = Protocol::instance().begin();
    if (err != ESP_OK) {
        return err;
    }

#if DEVICE_RUNTIME_HAS_ESPNOW
    if (cfg.start_espnow) {
        err = startEspNow();
        if (err != ESP_OK) {
            return err;
        }
    }
#endif

    Protocol& proto = Protocol::instance();

    proto.setCommandHandler([this](uint16_t src, DeviceType type, uint8_t fn, const uint8_t* p,
                                   uint8_t len) { return dispatch(src, type, fn, p, len); });

    PairingAgent::instance().begin();

    HeartbeatSender& hb = HeartbeatSender::instance();
    hb.begin();
    hb.setStatusProvider(_cfg.status);

    _ready = true;
    ESP_LOGI(TAG, "%s runtime up, fw %u.%u, uid 0x%04X", deviceTypeName(cfg.type),
             static_cast<unsigned>(cfg.fw_version >> 8),
             static_cast<unsigned>(cfg.fw_version & 0xFF), me.uid());
    return ESP_OK;
}

void DeviceRuntime::tick() {
    if (!_ready) {
        return;
    }
    /*
     * Announce while unpaired, heartbeat once paired. Both are no-ops in the
     * state they do not apply to, so calling both unconditionally is correct
     * and keeps the caller's loop trivial.
     */
    PairingAgent::instance().update();
    HeartbeatSender::instance().update();
}

void DeviceRuntime::notifyStateChanged() {
    if (_ready) {
        HeartbeatSender::instance().notifyChanged();
    }
}

esp_err_t DeviceRuntime::ingest(const uint8_t* data, size_t len, Transport via,
                                const uint8_t* link_addr) {
    return Protocol::instance().ingest(data, len, via, link_addr);
}

/* ─── Dispatch ───────────────────────────────────────────────────────────── */

AckStatus DeviceRuntime::dispatch(uint16_t src_uid, DeviceType type, uint8_t function_code,
                                  const uint8_t* params, uint8_t len) {
    /*
     * Universal codes first. A device never implements PING or FACTORY_RESET,
     * which is most of what the six mains used to duplicate.
     */
    if (function_code >= static_cast<uint8_t>(FnCommon::PING)) {
        return handleCommon(src_uid, function_code, params, len);
    }

    /*
     * Guard on device type. A controller with a stale registry could address
     * this node as something it is not, and applying a garage-door OPEN to a
     * light because the codes happen to collide would be a real fault.
     * Function codes are only unique within a type - that is the design.
     */
    if (type != _cfg.type) {
        ESP_LOGW(TAG, "0x%04X addressed us as %s, we are %s", src_uid, deviceTypeName(type),
                 deviceTypeName(_cfg.type));
        return AckStatus::WRONG_TYPE;
    }

    return _cfg.on_command(src_uid, function_code, params, len);
}

AckStatus DeviceRuntime::handleCommon(uint16_t src_uid, uint8_t function_code,
                                      const uint8_t* params, uint8_t len) {
    HeartbeatSender& hb = HeartbeatSender::instance();

    switch (static_cast<FnCommon>(function_code)) {
        case FnCommon::PING:
            return AckStatus::OK;

        case FnCommon::IDENTIFY:
            if (_cfg.on_identify) {
                _cfg.on_identify();
            }
            return AckStatus::OK;

        case FnCommon::QUERY_STATE: {
            uint8_t state[PROTO_PARAM_MAX] = {0};
            const uint8_t n                = _cfg.status(state, PROTO_PARAM_MAX);
            Protocol::instance().sendStateResponse(src_uid, state, n);
            return AckStatus::OK;
        }

        case FnCommon::PAIR_DEVICE: {
            const AckStatus rc = PairingAgent::instance().handlePairCommand(src_uid, params, len);
            if (rc == AckStatus::OK) {
                /* Newly paired: report at once so the controller does not wait
                 * a full heartbeat interval to see any state. */
                hb.notifyChanged();
            }
            return rc;
        }

        case FnCommon::WAKE_POLL:
            hb.onWakePoll();
            return AckStatus::OK;

        case FnCommon::SUPPRESS_BEAT:
            hb.onSuppressCommand();
            return AckStatus::OK;

        case FnCommon::RESUME_BEAT:
            hb.onResumeCommand();
            return AckStatus::OK;

        case FnCommon::REBOOT:
            ESP_LOGW(TAG, "reboot requested by 0x%04X", src_uid);
            /*
             * Write the anti-replay marks before going down. They are
             * otherwise only written every few minutes to spare the flash,
             * which leaves the frames since the last write replayable — and a
             * reboot we asked for is exactly the case where that is avoidable.
             */
            SecureChannel::instance().flush();
            if (_cfg.on_shutdown) {
                _cfg.on_shutdown();
            }
            /*
             * Deliberately not rebooting inside the receive path. The ACK has
             * not been transmitted yet, and resetting here would leave the
             * sender waiting out its whole fallback chain for a reply that was
             * never sent. The caller reboots from its own loop.
             */
            _reboot_pending = true;
            return AckStatus::OK;

        case FnCommon::FACTORY_RESET:
            ESP_LOGW(TAG, "factory reset requested by 0x%04X", src_uid);
            SecureChannel::instance().flush();
            if (_cfg.on_shutdown) {
                _cfg.on_shutdown();
            }
            PairingAgent::instance().unpair();
            _reboot_pending = true;
            return AckStatus::OK;

        case FnCommon::OTA_CHECK:
        case FnCommon::SET_NAME:
        case FnCommon::STATE_RESPONSE:
            /* Not handled by the runtime; a device may implement them. */
            return _cfg.on_command(src_uid, function_code, params, len);
    }
    return AckStatus::UNKNOWN_FN;
}
