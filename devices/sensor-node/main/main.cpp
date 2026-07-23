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
#include "esp_random.h"   /* esp_random() — separate header since IDF v5 */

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
 * CONSTANTS
 * ═══════════════════════════════════════════════════════════════════════ */

static constexpr uint32_t HEARTBEAT_PERIOD_MS   = 5000;  /**< Registry heartbeat interval. */
static constexpr uint32_t OFFLINE_TIMEOUT_MS    = 30000; /**< Peer considered offline after this. */
static constexpr uint32_t DEFAULT_REPORT_MS     = 15000; /**< Default sensor broadcast period. */
static constexpr uint32_t LONG_PRESS_MS         = 3000;  /**< Button hold time → factory reset. */
static constexpr uint32_t RESTART_DELAY_MS      = 500;   /**< Grace delay before esp_restart(). */
static constexpr uint32_t MAIN_LOOP_PERIOD_MS   = 50;    /**< Main loop poll interval. */
static constexpr uint8_t  ESPNOW_CHANNEL        = 1;     /**< Wi-Fi channel used for ESP-NOW. */
static constexpr uint8_t  FW_VERSION_MAJOR      = 2;     /**< Firmware major version. */
static constexpr uint8_t  FW_VERSION_MINOR      = 0;     /**< Firmware minor version. */

/* Simulated-sensor clamps (see readSensor()). */
static constexpr float SIM_TEMP_MIN_C     = 10.0f;
static constexpr float SIM_TEMP_MAX_C     = 40.0f;
static constexpr float SIM_HUMIDITY_MIN   = 20.0f;
static constexpr float SIM_HUMIDITY_MAX   = 90.0f;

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
 * @brief Simulated sensor read with realistic random drift.
 *
 * @details Applies a small random delta (±0.5 °C, ±1 %RH) per call and
 * clamps to the SIM_* bounds above.
 *
 * TODO: Replace body with real I2C reads:
 *   aht10_read(&current_temp, &current_humidity);
 */
static void readSensor() {
    float td = ((float)(esp_random() % 200) - 100) / 200.0f;
    float hd = ((float)(esp_random() % 200) - 100) / 100.0f;
    current_temp += td;
    current_humidity += hd;
    if (current_temp < SIM_TEMP_MIN_C) current_temp = SIM_TEMP_MIN_C;
    if (current_temp > SIM_TEMP_MAX_C) current_temp = SIM_TEMP_MAX_C;
    if (current_humidity < SIM_HUMIDITY_MIN) current_humidity = SIM_HUMIDITY_MIN;
    if (current_humidity > SIM_HUMIDITY_MAX) current_humidity = SIM_HUMIDITY_MAX;
    reading_count++;
}

/**
 * @brief Broadcast temperature + humidity to the ecosystem.
 *
 * @details Humidity is sent as a big-endian u16 in hundredths of a percent.
 */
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

static const uint8_t bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};

/**
 * @brief ESP-NOW receive callback — feeds registry + protocol parsers.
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
 * COMMAND / QUERY HANDLERS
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
        case CmdId::PING:
            return AckStatus::OK;

        case CmdId::IDENTIFY:
            buzzer.chirp();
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
 * @brief Answer a state/temperature query from another device.
 */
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
        cfg.setU8(ConfigKeys::FW_MAJOR, FW_VERSION_MAJOR);
        cfg.setU8(ConfigKeys::FW_MINOR, FW_VERSION_MINOR);
        cfg.setU8(ConfigKeys::TRANSPORTS, TRANSPORT_ESPNOW);
        cfg.setU32(ConfigKeys::HEARTBEAT_MS, HEARTBEAT_PERIOD_MS);
        cfg.setU32("report_ms", DEFAULT_REPORT_MS);
        cfg.setBool(ConfigKeys::CONFIGURED, true);
    }

    char name[32];
    cfg.getString(ConfigKeys::DEVICE_NAME, name, sizeof(name), "Temp Sensor");
    uint32_t report_ms = cfg.getU32("report_ms", DEFAULT_REPORT_MS);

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
        if (btn.isPressed() && btn.getPressedDuration() > LONG_PRESS_MS) {
            ESP_LOGW(TAG, "Long press → factory reset");
            buzzer.error();
            ConfigStore::instance().eraseAll();
            vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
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

        vTaskDelay(pdMS_TO_TICKS(MAIN_LOOP_PERIOD_MS));
    }
}
