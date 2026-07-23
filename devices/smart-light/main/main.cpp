/*
 * =============================================================================
 * FILE:        main.cpp
 * PROJECT:     Smart Light
 * AUTHOR:      AbedX69
 * VERSION:     2.0.0
 * PLATFORM:    Seeed XIAO ESP32-C6
 * =============================================================================
 *
 * Smart light device — joins ecosystem via ESP-NOW.
 *
 * HARDWARE:
 *   PWMDimmer → MOSFET gate → LED strip (gamma-corrected brightness)
 *   Button    → physical toggle (BOOT button, debounced)
 *   Buzzer    → audio feedback (pairing, identify, errors)
 *
 * WIRING:
 *     GPIO 15  → MOSFET gate (PWM) → LED strip
 *     GPIO 9   → Button (BOOT, active LOW)
 *     GPIO 4   → Buzzer (passive piezo)
 *
 * COMMANDS: ON, OFF, TOGGLE, SET_LEVEL, FADE_TO, SET_RGB,
 *           PING, IDENTIFY, REBOOT, FACTORY_RESET
 * =============================================================================
 */

#include <cstdio>
#include <cstring>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"

/* Hardware drivers */
#include "pwm_dimmer.h"
#include "button.h"
#include "buzzer.h"

/* Ecosystem */
#include "device_registry.h"
#include "config_store.h"
#include "message_protocol.h"
#include "provision_portal.h"

static const char* TAG = "SmartLight";

/* ═══════════════════════════════════════════════════════════════════════
 * CONSTANTS
 * ═══════════════════════════════════════════════════════════════════════ */

static constexpr uint8_t  LEVEL_MAX           = 255;   /**< Full brightness (8-bit). */
static constexpr uint32_t HEARTBEAT_PERIOD_MS = 5000;  /**< Registry heartbeat interval. */
static constexpr uint32_t OFFLINE_TIMEOUT_MS  = 30000; /**< Peer considered offline after this. */
static constexpr uint32_t LONG_PRESS_MS       = 3000;  /**< Button hold time → pairing mode. */
static constexpr uint32_t RESTART_DELAY_MS    = 500;   /**< Grace delay before esp_restart(). */
static constexpr uint32_t MAIN_LOOP_PERIOD_MS = 50;    /**< Main loop poll interval. */
static constexpr int      IDENTIFY_BLINKS     = 5;     /**< Blink count for IDENTIFY command. */
static constexpr uint32_t IDENTIFY_BLINK_MS   = 150;   /**< On/off time per IDENTIFY blink. */
static constexpr int      PAIRING_BLINKS      = 3;     /**< Blink count when entering pairing. */
static constexpr uint32_t PAIRING_BLINK_MS    = 100;   /**< On/off time per pairing blink. */
static constexpr uint8_t  ESPNOW_CHANNEL      = 1;     /**< Wi-Fi channel used for ESP-NOW. */
static constexpr uint8_t  FW_VERSION_MAJOR    = 2;     /**< Firmware major version. */
static constexpr uint8_t  FW_VERSION_MINOR    = 0;     /**< Firmware minor version. */

/* ═══════════════════════════════════════════════════════════════════════
 * PINS
 * ═══════════════════════════════════════════════════════════════════════ */

#ifndef PIN_PWM
#define PIN_PWM     GPIO_NUM_15
#endif
#ifndef PIN_BTN
#define PIN_BTN     GPIO_NUM_9
#endif
#ifndef PIN_BZR
#define PIN_BZR     GPIO_NUM_4
#endif

/* ═══════════════════════════════════════════════════════════════════════
 * HARDWARE OBJECTS
 * ═══════════════════════════════════════════════════════════════════════ */

/* PWMDimmer: LEDC Timer0/Ch0, 5kHz, 10-bit, gamma correction built in.
 * Replaces raw ledc_timer_config + ledc_channel_config + gamma table. */
static PWMDimmer dimmer(PIN_PWM, LEDC_CHANNEL_0, LEDC_TIMER_0);

/* Button: GPIO with pull-up, 50ms debounce, edge detection.
 * Replaces raw gpio_config + ISR + volatile flag + manual debounce. */
static Button btn(PIN_BTN);

/* Buzzer: LEDC Timer1/Ch1 (separate from dimmer).
 * Provides click, beep, chirp, success, error presets. */
static Buzzer buzzer(PIN_BZR);

/* ═══════════════════════════════════════════════════════════════════════
 * LIGHT STATE
 * ═══════════════════════════════════════════════════════════════════════ */

static bool     light_on      = false;
static uint8_t  light_level   = LEVEL_MAX;
static uint8_t  default_level = LEVEL_MAX;

/**
 * @brief Apply an on/off + brightness state to the dimmer and cache it.
 *
 * @param on    True to turn the light on.
 * @param level Brightness 0-255 (gamma correction applied by PWMDimmer).
 */
static void setLight(bool on, uint8_t level) {
    light_on = on;
    light_level = level;
    if (on) {
        dimmer.setBrightness(level * 100 / LEVEL_MAX, true);
        ESP_LOGI(TAG, "Light ON  level=%d (%d%%)", level, level * 100 / LEVEL_MAX);
    } else {
        dimmer.off();
        ESP_LOGI(TAG, "Light OFF");
    }
}

/**
 * @brief Broadcast the current light state to the ecosystem.
 */
static void reportState() {
    uint8_t state[2] = { (uint8_t)(light_on ? 1 : 0), light_level };
    MessageProtocol::instance().broadcastState(CmdId::REPORT_LIGHT_STATE, state, 2);
}

/* ═══════════════════════════════════════════════════════════════════════
 * ESP-NOW TRANSPORT
 * ═══════════════════════════════════════════════════════════════════════ */

static const uint8_t bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};

/**
 * @brief ESP-NOW receive callback — feeds registry + protocol parsers.
 *
 * @param info ESP-NOW receive metadata (source MAC etc.).
 * @param data Raw packet bytes.
 * @param len  Packet length in bytes.
 */
static void recv_cb(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    DeviceRegistry::instance().processAnnouncement(data, (uint8_t)len);
    MessageProtocol::instance().processMessage(data, (uint8_t)len);
}

/**
 * @brief Broadcast transport shim for registry/protocol.
 */
static esp_err_t bcast_send(const uint8_t* data, uint8_t len) {
    return esp_now_send(bcast, data, len);
}

/**
 * @brief Unicast transport shim — lazily registers the peer first.
 */
static esp_err_t uni_send(const uint8_t dst[6], const uint8_t* data, uint8_t len) {
    if (!esp_now_is_peer_exist(dst)) {
        esp_now_peer_info_t p = {};
        memcpy(p.peer_addr, dst, ESP_NOW_ETH_ALEN);
        p.channel = ESPNOW_CHANNEL; p.encrypt = false;
        esp_now_add_peer(&p);
    }
    return esp_now_send(dst, data, len);
}

/**
 * @brief Bring up Wi-Fi STA + ESP-NOW and register the broadcast peer.
 */
static void initESPNOW() {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wc));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(recv_cb));

    esp_now_peer_info_t p = {};
    memcpy(p.peer_addr, bcast, ESP_NOW_ETH_ALEN);
    p.channel = ESPNOW_CHANNEL; p.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&p));
}

/* ═══════════════════════════════════════════════════════════════════════
 * COMMAND HANDLER
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Handle an incoming ecosystem command.
 *
 * @param cmd     Command ID.
 * @param payload Command payload bytes (may be null when len == 0).
 * @param len     Payload length.
 * @param src     Sender MAC address.
 * @return Ack status reported back to the sender.
 */
static AckStatus onCommand(CmdId cmd, const uint8_t* payload,
                             uint8_t len, const uint8_t src[6]) {
    switch (cmd) {
        case CmdId::ON:
            setLight(true, light_level > 0 ? light_level : default_level);
            reportState();
            return AckStatus::OK;

        case CmdId::OFF:
            setLight(false, light_level);
            reportState();
            return AckStatus::OK;

        case CmdId::TOGGLE:
            if (light_on) setLight(false, light_level);
            else setLight(true, light_level > 0 ? light_level : default_level);
            reportState();
            return AckStatus::OK;

        case CmdId::SET_LEVEL:
            if (len < 1) return AckStatus::FAIL;
            setLight(payload[0] > 0, payload[0]);
            reportState();
            return AckStatus::OK;

        case CmdId::FADE_TO:
            if (len < 3) return AckStatus::FAIL;
            {
                uint8_t target = payload[0];
                uint16_t ms = (payload[1] << 8) | payload[2];
                dimmer.fadeTo(target * 100 / 255, ms, true);
                light_on = (target > 0);
                light_level = target;
                ESP_LOGI(TAG, "Fade → %d over %dms", target, ms);
            }
            return AckStatus::OK;

        case CmdId::SET_RGB:
            if (len < 3) return AckStatus::FAIL;
            {
                /* ITU-R BT.601 luma coefficients — map RGB to perceived brightness. */
                uint8_t lum = (uint8_t)(payload[0]*0.299f + payload[1]*0.587f + payload[2]*0.114f);
                setLight(lum > 0, lum);
                reportState();
            }
            return AckStatus::OK;

        case CmdId::PING:
            return AckStatus::OK;

        case CmdId::IDENTIFY:
            buzzer.chirp();
            for (int i = 0; i < IDENTIFY_BLINKS; i++) {
                dimmer.on(); vTaskDelay(pdMS_TO_TICKS(IDENTIFY_BLINK_MS));
                dimmer.off(); vTaskDelay(pdMS_TO_TICKS(IDENTIFY_BLINK_MS));
            }
            setLight(light_on, light_level);
            return AckStatus::OK;

        case CmdId::REBOOT:
            buzzer.beep();
            vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
            esp_restart();
            return AckStatus::OK;

        case CmdId::FACTORY_RESET:
            buzzer.error();
            ConfigStore::instance().eraseAll();
            vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
            esp_restart();
            return AckStatus::OK;

        default:
            return AckStatus::UNKNOWN_CMD;
    }
}

/**
 * @brief Answer a state query from another device.
 *
 * @param query Query command ID.
 * @param src   Requester MAC address.
 * @param seq   Sequence number to echo in the reply.
 */
static void onQuery(CmdId query, const uint8_t src[6], uint16_t seq) {
    MessageProtocol& msg = MessageProtocol::instance();
    if (query == CmdId::GET_STATE) {
        uint8_t on = light_on ? 1 : 0;
        msg.sendStateTo(src, CmdId::REPORT_ON_OFF, seq, &on, 1);
        msg.sendStateTo(src, CmdId::REPORT_LEVEL, seq, &light_level, 1);
    }
}

/**
 * @brief Log device join/leave events from the registry.
 */
static void onRegistryEvent(const RegistryEventInfo* info) {
    if (!info || !info->device) return;
    if (info->event == RegistryEvent::DEVICE_JOINED)
        ESP_LOGI(TAG, "\"%s\" joined", info->device->name);
    else if (info->event == RegistryEvent::DEVICE_LEFT)
        ESP_LOGW(TAG, "\"%s\" left", info->device->name);
}

/* ═══════════════════════════════════════════════════════════════════════
 * MAIN
 * ═══════════════════════════════════════════════════════════════════════ */

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "╔══════════════════════════════════════════╗");
    ESP_LOGI(TAG, "║         SMART LIGHT v2.0                 ║");
    ESP_LOGI(TAG, "║         PWMDimmer + Button + Buzzer       ║");
    ESP_LOGI(TAG, "╚══════════════════════════════════════════╝");

    /* NVS */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase(); nvs_flash_init();
    }

    /* Config */
    ConfigStore& cfg = ConfigStore::instance();
    cfg.begin();

    if (!cfg.getBool(ConfigKeys::CONFIGURED, false)) {
        cfg.setString(ConfigKeys::DEVICE_NAME, "Smart Light");
        cfg.setU8(ConfigKeys::DEVICE_ROLE, (uint8_t)DeviceRole::LIGHT);
        cfg.setU8(ConfigKeys::GROUP_ID, 1);
        cfg.setU8(ConfigKeys::FW_MAJOR, FW_VERSION_MAJOR);
        cfg.setU8(ConfigKeys::FW_MINOR, FW_VERSION_MINOR);
        cfg.setU8(ConfigKeys::TRANSPORTS, TRANSPORT_ESPNOW);
        cfg.setU32(ConfigKeys::HEARTBEAT_MS, HEARTBEAT_PERIOD_MS);
        cfg.setU8("brightness", LEVEL_MAX);
        cfg.setBool(ConfigKeys::CONFIGURED, true);
    }

    char name[32];
    cfg.getString(ConfigKeys::DEVICE_NAME, name, sizeof(name), "Smart Light");
    default_level = cfg.getU8("brightness", LEVEL_MAX);
    light_level = default_level;

    /* ── Hardware ──────────────────────────────────────────────────── */
    dimmer.init();
    dimmer.off();
    ESP_LOGI(TAG, "PWMDimmer OK (GPIO%d)", PIN_PWM);

    btn.init();
    ESP_LOGI(TAG, "Button OK (GPIO%d)", PIN_BTN);

    buzzer.init();
    ESP_LOGI(TAG, "Buzzer OK (GPIO%d)", PIN_BZR);

    /* ── Provisioning (if unconfigured) ───────────────────────────── */
    ProvisionPortal& portal = ProvisionPortal::instance();
    if (portal.needsProvisioning()) {
        buzzer.chirp();
        portal.begin(DeviceRole::LIGHT);
    }

    /* ── Network ───────────────────────────────────────────────────── */
    initESPNOW();

    DeviceRegistry& reg = DeviceRegistry::instance();
    DeviceIdentity me;
    me.role = DeviceRole::LIGHT;
    me.transports = TRANSPORT_ESPNOW;
    me.fw_major = cfg.getU8(ConfigKeys::FW_MAJOR, FW_VERSION_MAJOR);
    me.fw_minor = cfg.getU8(ConfigKeys::FW_MINOR, FW_VERSION_MINOR);
    me.state_flags = STATE_FLAG_ONLINE | STATE_FLAG_CONFIGURED;
    me.setName(name);

    reg.setSelf(me);
    reg.setEventCallback(onRegistryEvent);
    reg.registerTransport(TRANSPORT_ESPNOW, bcast_send);
    reg.begin(cfg.getU32(ConfigKeys::HEARTBEAT_MS, HEARTBEAT_PERIOD_MS), OFFLINE_TIMEOUT_MS);

    MessageProtocol& msg = MessageProtocol::instance();
    msg.begin();
    msg.registerTransport(TRANSPORT_ESPNOW, bcast_send, uni_send);
    msg.setCommandHandler(onCommand);
    msg.setQueryHandler(onQuery);

    buzzer.success();
    setLight(false, 0);
    ESP_LOGI(TAG, "Smart Light ready.\n");

    /* ── Main Loop ─────────────────────────────────────────────────── */
    while (true) {
        btn.update();

        /* Short press: toggle */
        if (btn.wasPressed()) {
            if (light_on) setLight(false, light_level);
            else setLight(true, default_level);
            buzzer.click();
            reportState();
            ESP_LOGI(TAG, "Button → %s", light_on ? "ON" : "OFF");
        }

        /* Long press (>3s): enter pairing mode */
        if (btn.isPressed() && btn.getPressedDuration() > LONG_PRESS_MS) {
            buzzer.chirp();
            for (int i = 0; i < PAIRING_BLINKS; i++) {
                dimmer.on(); vTaskDelay(pdMS_TO_TICKS(PAIRING_BLINK_MS));
                dimmer.off(); vTaskDelay(pdMS_TO_TICKS(PAIRING_BLINK_MS));
            }
            setLight(light_on, light_level);
        }

        vTaskDelay(pdMS_TO_TICKS(MAIN_LOOP_PERIOD_MS));
    }
}
