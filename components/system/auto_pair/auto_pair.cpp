/*
 * =============================================================================
 * FILE:        auto_pair.cpp
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * =============================================================================
 */

#include "auto_pair.h"
#include "esp_timer.h"

static const char* TAG = "AutoPair";

/* Pair request interval: broadcast every 2 seconds while unpaired */
#define PAIR_REQUEST_INTERVAL_US    (2000000LL)
/* Give up after 60 retries (2 minutes) then restart */
#define PAIR_MAX_RETRIES            60
/* After rejection, wait 10 seconds before retrying */
#define PAIR_REJECT_COOLDOWN_US     (10000000LL)

/* We reuse message protocol CmdIds for pairing:
 *   CUSTOM_0 = PAIR_REQUEST
 *   CUSTOM_1 = PAIR_ACCEPT
 *   CUSTOM_2 = PAIR_REJECT
 */
static const CmdId CMD_PAIR_REQUEST = CmdId::CUSTOM_0;
static const CmdId CMD_PAIR_ACCEPT  = CmdId::CUSTOM_1;
static const CmdId CMD_PAIR_REJECT  = CmdId::CUSTOM_2;

/* NVS keys */
static const char* NVS_PAIRED_KEY   = "paired";
static const char* NVS_CTRL_MAC_KEY = "pair_mac_1";

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

/* =============================================================================
 * SINGLETON
 * ========================================================================== */

AutoPair& AutoPair::instance() {
    static AutoPair inst;
    return inst;
}

AutoPair::AutoPair()
    : _is_controller(false)
    , _state(PairState::UNPAIRED)
    , _role(DeviceRole::UNKNOWN)
    , _last_request_us(0)
    , _retry_count(0)
    , _pending_count(0)
    , _request_cb(nullptr)
    , _result_cb(nullptr)
    , _led_cb(nullptr)
{
    memset(_name, 0, sizeof(_name));
    memset(_controller_mac, 0, sizeof(_controller_mac));
    memset(_pending, 0, sizeof(_pending));
}

/* =============================================================================
 * DEVICE SIDE
 * ========================================================================== */

esp_err_t AutoPair::begin(DeviceRole role, const char* name) {
    _is_controller = false;
    _role = role;
    strncpy(_name, name, DEVICE_NAME_LEN - 1);

    /* Check NVS for existing pairing */
    loadPairing();

    if (_state == PairState::PAIRED) {
        ESP_LOGI(TAG, "Already paired to controller %02X:%02X:%02X:%02X:%02X:%02X",
                 _controller_mac[0], _controller_mac[1], _controller_mac[2],
                 _controller_mac[3], _controller_mac[4], _controller_mac[5]);
        if (_led_cb) _led_cb(PairLED::OFF);
    } else {
        ESP_LOGI(TAG, "Not paired — will broadcast pair requests");
        _state = PairState::REQUESTING;
        if (_led_cb) _led_cb(PairLED::FAST_BLINK);
    }

    return ESP_OK;
}

bool AutoPair::isPaired() const { return _state == PairState::PAIRED; }

const uint8_t* AutoPair::getControllerMAC() const { return _controller_mac; }

PairState AutoPair::getState() const { return _state; }

void AutoPair::update() {
    if (_is_controller || _state == PairState::PAIRED) return;

    int64_t now = esp_timer_get_time();

    switch (_state) {
        case PairState::REQUESTING: {
            if (now - _last_request_us > PAIR_REQUEST_INTERVAL_US) {
                sendPairRequest();
                _last_request_us = now;
                _retry_count++;

                if (_retry_count >= PAIR_MAX_RETRIES) {
                    ESP_LOGW(TAG, "No controller found after %d retries, restarting",
                             PAIR_MAX_RETRIES);
                    _retry_count = 0;
                }
            }
            break;
        }

        case PairState::REJECTED: {
            /* Wait cooldown then retry */
            if (now - _last_request_us > PAIR_REJECT_COOLDOWN_US) {
                ESP_LOGI(TAG, "Retrying after rejection...");
                _state = PairState::REQUESTING;
                if (_led_cb) _led_cb(PairLED::FAST_BLINK);
            }
            break;
        }

        default:
            break;
    }
}

void AutoPair::unpair() {
    ConfigStore& cfg = ConfigStore::instance();
    cfg.eraseKey(NVS_PAIRED_KEY);
    cfg.eraseKey(NVS_CTRL_MAC_KEY);
    memset(_controller_mac, 0, 6);
    _state = PairState::UNPAIRED;
    ESP_LOGW(TAG, "Unpaired. Restart to begin pairing.");
}

/* =============================================================================
 * CONTROLLER SIDE
 * ========================================================================== */

esp_err_t AutoPair::beginAsController() {
    _is_controller = true;
    _state = PairState::PAIRED;  /* Controller is always "paired" */
    ESP_LOGI(TAG, "Running as controller — listening for pair requests");
    return ESP_OK;
}

esp_err_t AutoPair::acceptDevice(const uint8_t mac[6]) {
    sendPairResponse(mac, true);

    /* Remove from pending */
    for (uint8_t i = 0; i < _pending_count; i++) {
        if (memcmp(_pending[i].mac, mac, 6) == 0) {
            /* Shift remaining */
            for (uint8_t j = i; j < _pending_count - 1; j++) {
                _pending[j] = _pending[j + 1];
            }
            _pending_count--;
            break;
        }
    }

    ESP_LOGI(TAG, "Accepted device %02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return ESP_OK;
}

esp_err_t AutoPair::rejectDevice(const uint8_t mac[6]) {
    sendPairResponse(mac, false);

    /* Remove from pending */
    for (uint8_t i = 0; i < _pending_count; i++) {
        if (memcmp(_pending[i].mac, mac, 6) == 0) {
            for (uint8_t j = i; j < _pending_count - 1; j++) {
                _pending[j] = _pending[j + 1];
            }
            _pending_count--;
            break;
        }
    }

    ESP_LOGI(TAG, "Rejected device");
    return ESP_OK;
}

uint8_t AutoPair::getPendingCount() const { return _pending_count; }

const PairRequestInfo* AutoPair::getPending(uint8_t index) const {
    if (index >= _pending_count) return nullptr;
    return &_pending[index];
}

/* =============================================================================
 * MESSAGE HANDLING
 * =============================================================================
 * 
 * This gets called from the device's command handler when it
 * receives a CUSTOM_0/1/2 command. Wire it up like:
 * 
 *   AckStatus onCommand(CmdId cmd, ...) {
 *       if (cmd == CmdId::CUSTOM_0 || cmd == CmdId::CUSTOM_1 || ...) {
 *           AutoPair::instance().processPairMessage(cmd, payload, len, src);
 *           return AckStatus::OK;
 *       }
 *       ...
 *   }
 * ========================================================================== */

void AutoPair::processPairMessage(CmdId cmd, const uint8_t* payload,
                                    uint8_t len, const uint8_t src_mac[6]) {

    if (_is_controller && cmd == CMD_PAIR_REQUEST) {
        /* Controller received a pair request from a device */
        if (len < 2) return;

        /* Check if already pending */
        for (uint8_t i = 0; i < _pending_count; i++) {
            if (memcmp(_pending[i].mac, src_mac, 6) == 0) return;
        }

        if (_pending_count >= MAX_PENDING) {
            ESP_LOGW(TAG, "Pending queue full, ignoring request");
            return;
        }

        /* Parse request payload: [role(1), name(up to 9)] */
        PairRequestInfo& info = _pending[_pending_count];
        memcpy(info.mac, src_mac, 6);
        info.role = (DeviceRole)payload[0];
        info.fw_version = (payload[1] << 8);
        if (len > 2) {
            memcpy(info.name, payload + 2, len - 2 < DEVICE_NAME_LEN ? len - 2 : DEVICE_NAME_LEN - 1);
        }
        _pending_count++;

        ESP_LOGI(TAG, "╔═ PAIR REQUEST ════════════════════════╗");
        ESP_LOGI(TAG, "║  \"%s\" (%02X:%02X) wants to pair       ║",
                 info.name, src_mac[4], src_mac[5]);
        ESP_LOGI(TAG, "╚═══════════════════════════════════════╝");

        if (_request_cb) {
            _request_cb(&info);
        }

    } else if (!_is_controller && cmd == CMD_PAIR_ACCEPT) {
        /* Device received acceptance from controller */
        memcpy(_controller_mac, src_mac, 6);
        _state = PairState::PAIRED;
        savePairing();

        ESP_LOGI(TAG, "╔═ PAIRED! ═════════════════════════════╗");
        ESP_LOGI(TAG, "║  Controller: %02X:%02X:%02X:%02X:%02X:%02X    ║",
                 src_mac[0], src_mac[1], src_mac[2],
                 src_mac[3], src_mac[4], src_mac[5]);
        ESP_LOGI(TAG, "╚═══════════════════════════════════════╝");

        if (_led_cb) _led_cb(PairLED::SOLID_ON);
        if (_result_cb) _result_cb(true);

    } else if (!_is_controller && cmd == CMD_PAIR_REJECT) {
        /* Device was rejected */
        _state = PairState::REJECTED;
        _last_request_us = esp_timer_get_time();
        ESP_LOGW(TAG, "Pair request rejected. Will retry in 10s.");

        if (_led_cb) _led_cb(PairLED::TRIPLE_BLINK);
        if (_result_cb) _result_cb(false);
    }
}

/* =============================================================================
 * INTERNAL
 * ========================================================================== */

void AutoPair::sendPairRequest() {
    MessageProtocol& msg = MessageProtocol::instance();

    /* Payload: [role(1), fw_major(1), name(up to 8)] */
    uint8_t payload[MSG_PAYLOAD_MAX];
    payload[0] = (uint8_t)_role;
    payload[1] = 1;  /* fw major */
    uint8_t name_len = strlen(_name);
    if (name_len > MSG_PAYLOAD_MAX - 2) name_len = MSG_PAYLOAD_MAX - 2;
    memcpy(payload + 2, _name, name_len);

    msg.broadcastCommand(CMD_PAIR_REQUEST, payload, 2 + name_len);

    ESP_LOGD(TAG, "Sent pair request #%d", _retry_count);
}

void AutoPair::sendPairResponse(const uint8_t dst_mac[6], bool accept) {
    MessageProtocol& msg = MessageProtocol::instance();
    CmdId resp_cmd = accept ? CMD_PAIR_ACCEPT : CMD_PAIR_REJECT;
    msg.sendCommand(dst_mac, resp_cmd);
}

void AutoPair::loadPairing() {
    ConfigStore& cfg = ConfigStore::instance();

    if (cfg.getBool(NVS_PAIRED_KEY, false)) {
        size_t mac_len = 6;
        esp_err_t ret = cfg.getBlob(NVS_CTRL_MAC_KEY, _controller_mac, &mac_len);
        if (ret == ESP_OK && mac_len == 6) {
            _state = PairState::PAIRED;
            return;
        }
    }
    _state = PairState::UNPAIRED;
}

void AutoPair::savePairing() {
    ConfigStore& cfg = ConfigStore::instance();
    cfg.setBool(NVS_PAIRED_KEY, true);
    cfg.setBlob(NVS_CTRL_MAC_KEY, _controller_mac, 6);
}

/* Callbacks */
void AutoPair::setPairRequestCallback(PairRequestCb cb) { _request_cb = cb; }
void AutoPair::setPairResultCallback(PairResultCb cb) { _result_cb = cb; }
void AutoPair::setLEDCallback(PairLEDCb cb) { _led_cb = cb; }
