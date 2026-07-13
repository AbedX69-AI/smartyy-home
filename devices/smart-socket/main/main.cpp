/*
 * =============================================================================
 * FILE:        main.cpp
 * PROJECT:     Smart Socket
 * AUTHOR:      AbedX69
 * VERSION:     2.0.0
 * PLATFORM:    Any ESP32 variant
 * =============================================================================
 *
 * Smart wall outlet / power plug with relay control.
 *
 * HARDWARE:
 *   Relay    → mains switching (active HIGH module)
 *   Button   → physical toggle
 *   Buzzer   → feedback (pair chirp, identify, errors)
 *   LED      → status indicator (mirrors relay state)
 *
 * FEATURES:
 *   - ON/OFF/TOGGLE via ESP-NOW
 *   - Physical button toggle with debounce
 *   - State persistence (remembers on/off across reboots)
 *   - Long-press pairing mode
 *
 * WIRING:
 *     GPIO 16  → Relay control (active HIGH)
 *     GPIO 0   → Button (BOOT, active LOW)
 *     GPIO 4   → Buzzer (passive piezo)
 *     GPIO 2   → Status LED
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
#include "driver/gpio.h"

/* Hardware drivers */
#include "relay.h"
#include "button.h"
#include "buzzer.h"

/* Ecosystem */
#include "device_registry.h"
#include "config_store.h"
#include "message_protocol.h"
#include "provision_portal.h"

static const char* TAG = "SmartSocket";

/* ═══════════════════════════════════════════════════════════════════════
 * PINS
 * ═══════════════════════════════════════════════════════════════════════ */

#define PIN_RELAY   GPIO_NUM_16
#define PIN_BTN     GPIO_NUM_0
#define PIN_BZR     GPIO_NUM_4
#define PIN_LED     GPIO_NUM_2

/* ═══════════════════════════════════════════════════════════════════════
 * HARDWARE OBJECTS
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * Relay: active HIGH module. Handles GPIO init + boot-safe off state.
 * Replaces raw gpio_config + gpio_set_level.
 */
static Relay relay(PIN_RELAY, false);  /* activeLow=false → active HIGH */

/*
 * Button: 50ms debounce, wasPressed() edge detection.
 * Replaces raw ISR + volatile flag + manual debounce.
 */
static Button btn(PIN_BTN);

/*
 * Buzzer: click/beep/chirp/success/error presets.
 */
static Buzzer buzzer(PIN_BZR);

/* ═══════════════════════════════════════════════════════════════════════
 * SOCKET STATE
 * ═══════════════════════════════════════════════════════════════════════ */

static bool socket_on = false;

static void setSocket(bool on) {
    socket_on = on;

    if (on) relay.on(); else relay.off();
    gpio_set_level(PIN_LED, on ? 1 : 0);

    /* Persist for restore after reboot */
    ConfigStore::instance().setBool("last_state", on);

    ESP_LOGI(TAG, "Socket %s", on ? "ON" : "OFF");
}

static void reportState() {
    uint8_t val = socket_on ? 1 : 0;
    MessageProtocol::instance().broadcastState(CmdId::REPORT_ON_OFF, &val, 1);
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
            setSocket(true);
            reportState();
            return AckStatus::OK;

        case CmdId::OFF:
            setSocket(false);
            reportState();
            return AckStatus::OK;

        case CmdId::TOGGLE:
            setSocket(!socket_on);
            reportState();
            return AckStatus::OK;

        case CmdId::PING:
            return AckStatus::OK;

        case CmdId::IDENTIFY:
            buzzer.chirp();
            /* Blink LED 5x (don't disturb relay) */
            for (int i = 0; i < 5; i++) {
                gpio_set_level(PIN_LED, 1); vTaskDelay(pdMS_TO_TICKS(150));
                gpio_set_level(PIN_LED, 0); vTaskDelay(pdMS_TO_TICKS(150));
            }
            gpio_set_level(PIN_LED, socket_on ? 1 : 0);
            return AckStatus::OK;

        case CmdId::REBOOT:
            buzzer.beep();
            vTaskDelay(pdMS_TO_TICKS(500));
            esp_restart();
            return AckStatus::OK;

        case CmdId::FACTORY_RESET:
            setSocket(false);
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
    if (query == CmdId::GET_STATE) {
        uint8_t val = socket_on ? 1 : 0;
        MessageProtocol::instance().sendStateTo(src, CmdId::REPORT_ON_OFF, seq, &val, 1);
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
    ESP_LOGI(TAG, "║         SMART SOCKET v2.0                ║");
    ESP_LOGI(TAG, "║         Relay + Button + Buzzer           ║");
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
        cfg.setString(ConfigKeys::DEVICE_NAME, "Smart Socket");
        cfg.setU8(ConfigKeys::DEVICE_ROLE, (uint8_t)DeviceRole::SOCKET);
        cfg.setU8(ConfigKeys::GROUP_ID, 1);
        cfg.setU8(ConfigKeys::FW_MAJOR, 2);
        cfg.setU8(ConfigKeys::FW_MINOR, 0);
        cfg.setU8(ConfigKeys::TRANSPORTS, TRANSPORT_ESPNOW);
        cfg.setU32(ConfigKeys::HEARTBEAT_MS, 5000);
        cfg.setBool("restore_state", true);
        cfg.setBool(ConfigKeys::CONFIGURED, true);
    }

    char name[32];
    cfg.getString(ConfigKeys::DEVICE_NAME, name, sizeof(name), "Smart Socket");

    /* ── Hardware ──────────────────────────────────────────────────── */
    relay.init();
    ESP_LOGI(TAG, "Relay OK (GPIO%d)", PIN_RELAY);

    btn.init();
    ESP_LOGI(TAG, "Button OK (GPIO%d)", PIN_BTN);

    buzzer.init();
    ESP_LOGI(TAG, "Buzzer OK (GPIO%d)", PIN_BZR);

    /* LED output */
    gpio_config_t led = {};
    led.pin_bit_mask = (1ULL << PIN_LED);
    led.mode = GPIO_MODE_OUTPUT;
    gpio_config(&led);

    /* Restore previous state */
    if (cfg.getBool("restore_state", true)) {
        bool last = cfg.getBool("last_state", false);
        setSocket(last);
        ESP_LOGI(TAG, "Restored: %s", last ? "ON" : "OFF");
    }

    /* ── Provisioning ──────────────────────────────────────────────── */
    ProvisionPortal& portal = ProvisionPortal::instance();
    if (portal.needsProvisioning()) {
        buzzer.chirp();
        portal.begin(DeviceRole::SOCKET);
    }

    /* ── Network ───────────────────────────────────────────────────── */
    initESPNOW();

    DeviceRegistry& reg = DeviceRegistry::instance();
    DeviceIdentity me;
    me.role = DeviceRole::SOCKET;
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
    ESP_LOGI(TAG, "Smart Socket ready.\n");

    /* ── Main Loop ─────────────────────────────────────────────────── */
    while (true) {
        btn.update();

        /* Short press: toggle */
        if (btn.wasPressed()) {
            setSocket(!socket_on);
            buzzer.click();
            reportState();
            ESP_LOGI(TAG, "Button → %s", socket_on ? "ON" : "OFF");
        }

        /* Long press (>3s): pairing mode */
        if (btn.isPressed() && btn.getPressedDuration() > 3000) {
            buzzer.chirp();
            /* Blink LED to indicate pairing */
            for (int i = 0; i < 3; i++) {
                gpio_set_level(PIN_LED, 1); vTaskDelay(pdMS_TO_TICKS(100));
                gpio_set_level(PIN_LED, 0); vTaskDelay(pdMS_TO_TICKS(100));
            }
            gpio_set_level(PIN_LED, socket_on ? 1 : 0);
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
