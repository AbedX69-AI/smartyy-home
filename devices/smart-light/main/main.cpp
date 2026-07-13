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
static uint8_t  light_level   = 255;
static uint8_t  default_level = 255;

static void setLight(bool on, uint8_t level) {
    light_on = on;
    light_level = level;
    if (on) {
        dimmer.setBrightness(level * 100 / 255, true);
        ESP_LOGI(TAG, "Light ON  level=%d (%d%%)", level, level * 100 / 255);
    } else {
        dimmer.off();
        ESP_LOGI(TAG, "Light OFF");
    }
}

static void reportState() {
    uint8_t state[2] = { (uint8_t)(light_on ? 1 : 0), light_level };
    MessageProtocol::instance().broadcastState(CmdId::REPORT_LIGHT_STATE, state, 2);
}

/* ═══════════════════════════════════════════════════════════════════════
 * ESP-NOW TRANSPORT
 * ═══════════════════════════════════════════════════════════════════════ */

static uint8_t bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};

static void recv_cb(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    DeviceRegistry::instance().processAnnouncement(data, (uint8_t)len);
    MessageProtocol::instance().processMessage(data, (uint8_t)len);
}

static esp_err_t bcast_send(const uint8_t* data, uint8_t len) {
    return esp_now_send(bcast, data, len);
}

static esp_err_t uni_send(const uint8_t dst[6], const uint8_t* data, uint8_t len) {
    if (!esp_now_is_peer_exist(dst)) {
        esp_now_peer_info_t p = {};
        memcpy(p.peer_addr, dst, 6);
        p.channel = 1; p.encrypt = false;
        esp_now_add_peer(&p);
    }
    return esp_now_send(dst, data, len);
}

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
    memcpy(p.peer_addr, bcast, 6);
    p.channel = 1; p.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&p));
}

/* ═══════════════════════════════════════════════════════════════════════
 * COMMAND HANDLER
 * ═══════════════════════════════════════════════════════════════════════ */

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
                uint8_t lum = (uint8_t)(payload[0]*0.299f + payload[1]*0.587f + payload[2]*0.114f);
                setLight(lum > 0, lum);
                reportState();
            }
            return AckStatus::OK;

        case CmdId::PING:
            return AckStatus::OK;

        case CmdId::IDENTIFY:
            buzzer.chirp();
            for (int i = 0; i < 5; i++) {
                dimmer.on(); vTaskDelay(pdMS_TO_TICKS(150));
                dimmer.off(); vTaskDelay(pdMS_TO_TICKS(150));
            }
            setLight(light_on, light_level);
            return AckStatus::OK;

        case CmdId::REBOOT:
            buzzer.beep();
            vTaskDelay(pdMS_TO_TICKS(500));
            esp_restart();
            return AckStatus::OK;

        case CmdId::FACTORY_RESET:
            buzzer.error();
            ConfigStore::instance().eraseAll();
            vTaskDelay(pdMS_TO_TICKS(500));
            esp_restart();
            return AckStatus::OK;

        default:
            return AckStatus::UNKNOWN_CMD;
    }
}

static void onQuery(CmdId query, const uint8_t src[6], uint16_t seq) {
    MessageProtocol& msg = MessageProtocol::instance();
    if (query == CmdId::GET_STATE) {
        uint8_t on = light_on ? 1 : 0;
        msg.sendStateTo(src, CmdId::REPORT_ON_OFF, seq, &on, 1);
        msg.sendStateTo(src, CmdId::REPORT_LEVEL, seq, &light_level, 1);
    }
}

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
        cfg.setU8(ConfigKeys::FW_MAJOR, 2);
        cfg.setU8(ConfigKeys::FW_MINOR, 0);
        cfg.setU8(ConfigKeys::TRANSPORTS, TRANSPORT_ESPNOW);
        cfg.setU32(ConfigKeys::HEARTBEAT_MS, 5000);
        cfg.setU8("brightness", 255);
        cfg.setBool(ConfigKeys::CONFIGURED, true);
    }

    char name[32];
    cfg.getString(ConfigKeys::DEVICE_NAME, name, sizeof(name), "Smart Light");
    default_level = cfg.getU8("brightness", 255);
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
    me.fw_major = cfg.getU8(ConfigKeys::FW_MAJOR, 2);
    me.fw_minor = cfg.getU8(ConfigKeys::FW_MINOR, 0);
    me.state_flags = STATE_FLAG_ONLINE | STATE_FLAG_CONFIGURED;
    me.setName(name);

    reg.setSelf(me);
    reg.setEventCallback(onRegistryEvent);
    reg.registerTransport(TRANSPORT_ESPNOW, bcast_send);
    reg.begin(cfg.getU32(ConfigKeys::HEARTBEAT_MS, 5000), 30000);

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
        if (btn.isPressed() && btn.getPressedDuration() > 3000) {
            buzzer.chirp();
            for (int i = 0; i < 3; i++) {
                dimmer.on(); vTaskDelay(pdMS_TO_TICKS(100));
                dimmer.off(); vTaskDelay(pdMS_TO_TICKS(100));
            }
            setLight(light_on, light_level);
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
