/*
 * =============================================================================
 * FILE:        main.cpp
 * PROJECT:     Sensor Node
 * AUTHOR:      AbedX69
 * VERSION:     2.0.0
 * PLATFORM:    Any ESP32 variant
 * =============================================================================
 *
 * Temperature & humidity sensor node. Broadcasts readings periodically.
 *
 * HARDWARE:
 *   Button → factory reset (long press) / force-read (short press)
 *   Buzzer → startup chime, pairing chirp
 *   (Sensor: simulated — swap readSensor() for real I2C driver)
 *
 * WIRING:
 *     GPIO 9  → Button (BOOT, active LOW)
 *     GPIO 4  → Buzzer (passive piezo)
 *     GPIO 21 → I2C SDA (future: AHT10/SHT30/BME280)
 *     GPIO 22 → I2C SCL
 * =============================================================================
 */

#include <cstdio>
#include <cstring>
#include <cmath>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "esp_timer.h"

/* Hardware drivers */
#include "button.h"
#include "buzzer.h"

/* Ecosystem */
#include "device_registry.h"
#include "config_store.h"
#include "message_protocol.h"
#include "provision_portal.h"

static const char* TAG = "SensorNode";

/* ═══════════════════════════════════════════════════════════════════════
 * PINS
 * ═══════════════════════════════════════════════════════════════════════ */

#define PIN_BTN     GPIO_NUM_9
#define PIN_BZR     GPIO_NUM_4

/* ═══════════════════════════════════════════════════════════════════════
 * HARDWARE OBJECTS
 * ═══════════════════════════════════════════════════════════════════════ */

static Button btn(PIN_BTN);
static Buzzer buzzer(PIN_BZR);

/* ═══════════════════════════════════════════════════════════════════════
 * SENSOR READINGS
 * ═══════════════════════════════════════════════════════════════════════ */

static float    current_temp     = 22.0f;
static float    current_humidity = 55.0f;
static uint32_t reading_count    = 0;

/**
 * Simulated sensor with realistic drift.
 * TODO: Replace body with real I2C reads:
 *   aht10_read(&current_temp, &current_humidity);
 */
static void readSensor() {
    float td = ((float)(esp_random() % 200) - 100) / 200.0f;
    float hd = ((float)(esp_random() % 200) - 100) / 100.0f;
    current_temp += td;
    current_humidity += hd;
    if (current_temp < 10.0f) current_temp = 10.0f;
    if (current_temp > 40.0f) current_temp = 40.0f;
    if (current_humidity < 20.0f) current_humidity = 20.0f;
    if (current_humidity > 90.0f) current_humidity = 90.0f;
    reading_count++;
}

static void broadcastReadings() {
    MessageProtocol& msg = MessageProtocol::instance();
    msg.reportTemperature(current_temp);
    uint16_t hx = (uint16_t)(current_humidity * 100);
    uint8_t hp[2] = { (uint8_t)(hx >> 8), (uint8_t)(hx & 0xFF) };
    msg.sendState(CmdId::REPORT_HUMIDITY, hp, 2);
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
 * COMMAND / QUERY HANDLERS
 * ═══════════════════════════════════════════════════════════════════════ */

static AckStatus onCommand(CmdId cmd, const uint8_t* payload,
                             uint8_t len, const uint8_t src[6]) {
    switch (cmd) {
        case CmdId::PING:
            return AckStatus::OK;

        case CmdId::IDENTIFY:
            buzzer.chirp();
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
    if (query == CmdId::GET_STATE || query == CmdId::GET_TEMPERATURE) {
        msg.sendStateTo(src, CmdId::REPORT_TEMPERATURE, seq,
                         (uint8_t*)&current_temp, 4);
        uint16_t hx = (uint16_t)(current_humidity * 100);
        uint8_t hp[2] = { (uint8_t)(hx >> 8), (uint8_t)(hx & 0xFF) };
        msg.sendStateTo(src, CmdId::REPORT_HUMIDITY, seq, hp, 2);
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
    ESP_LOGI(TAG, "║       SENSOR NODE v2.0                    ║");
    ESP_LOGI(TAG, "║       Button + Buzzer                     ║");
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
        cfg.setString(ConfigKeys::DEVICE_NAME, "Temp Sensor");
        cfg.setU8(ConfigKeys::DEVICE_ROLE, (uint8_t)DeviceRole::SENSOR);
        cfg.setU8(ConfigKeys::GROUP_ID, 1);
        cfg.setU8(ConfigKeys::FW_MAJOR, 2);
        cfg.setU8(ConfigKeys::FW_MINOR, 0);
        cfg.setU8(ConfigKeys::TRANSPORTS, TRANSPORT_ESPNOW);
        cfg.setU32(ConfigKeys::HEARTBEAT_MS, 5000);
        cfg.setU32("report_ms", 15000);
        cfg.setBool(ConfigKeys::CONFIGURED, true);
    }

    char name[32];
    cfg.getString(ConfigKeys::DEVICE_NAME, name, sizeof(name), "Temp Sensor");
    uint32_t report_ms = cfg.getU32("report_ms", 15000);

    /* ── Hardware ──────────────────────────────────────────────────── */
    btn.init();
    buzzer.init();
    ESP_LOGI(TAG, "Button GPIO%d  Buzzer GPIO%d", PIN_BTN, PIN_BZR);

    /* ── Provisioning ──────────────────────────────────────────────── */
    ProvisionPortal& portal = ProvisionPortal::instance();
    if (portal.needsProvisioning()) {
        buzzer.chirp();
        portal.begin(DeviceRole::SENSOR);
    }

    /* ── Network ───────────────────────────────────────────────────── */
    initESPNOW();

    DeviceRegistry& reg = DeviceRegistry::instance();
    DeviceIdentity me;
    me.role = DeviceRole::SENSOR;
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
    ESP_LOGI(TAG, "Sensor Node ready. Report every %lums\n", (unsigned long)report_ms);

    /* ── Main Loop ─────────────────────────────────────────────────── */
    int64_t last_report = 0;

    while (true) {
        btn.update();

        /* Short press: force immediate reading + broadcast */
        if (btn.wasPressed()) {
            buzzer.click();
            readSensor();
            broadcastReadings();
            ESP_LOGI(TAG, "Forced read: T=%.1fC H=%.1f%%", current_temp, current_humidity);
        }

        /* Long press (>3s): factory reset */
        if (btn.isPressed() && btn.getPressedDuration() > 3000) {
            ESP_LOGW(TAG, "Long press → factory reset");
            buzzer.error();
            ConfigStore::instance().eraseAll();
            vTaskDelay(pdMS_TO_TICKS(500));
            esp_restart();
        }

        /* Periodic broadcast */
        int64_t now = esp_timer_get_time();
        if (now - last_report > (int64_t)report_ms * 1000LL) {
            last_report = now;
            readSensor();
            broadcastReadings();
            ESP_LOGI(TAG, "#%lu T=%.1fC H=%.1f%% (%d online)",
                     (unsigned long)reading_count, current_temp, current_humidity,
                     reg.getOnlineCount());
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
