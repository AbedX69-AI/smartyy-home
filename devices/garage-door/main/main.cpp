/*
 * =============================================================================
 * FILE:        main.cpp
 * PROJECT:     Garage Door Controller
 * AUTHOR:      AbedX69
 * VERSION:     2.0.0
 * PLATFORM:    Any ESP32 variant
 * =============================================================================
 *
 * Garage door motor controller with dual relay safety logic.
 *
 * HARDWARE:
 *   Relay x2  → motor direction (OPEN / CLOSE), active LOW modules
 *   Button x3 → wall-mount physical controls (open, close, stop)
 *   Buzzer    → audio warning before motor moves + error beeps
 *   Reed x2   → limit switches (fully open / fully closed detection)
 *
 * SAFETY:
 *   - Never activates both relays simultaneously (hardware interlock logic)
 *   - Auto-stop after 30s (motor timeout protection)
 *   - Reed switch auto-stop at travel limits
 *   - Buzzer warning before motor starts
 *   - Stop command kills both relays immediately
 *
 * WIRING:
 *     GPIO 16  → Relay OPEN (active LOW module)
 *     GPIO 17  → Relay CLOSE (active LOW module)
 *     GPIO 18  → Reed switch: fully open (active LOW, pull-up)
 *     GPIO 19  → Reed switch: fully closed (active LOW, pull-up)
 *     GPIO 5   → Button: OPEN (active LOW, pull-up)
 *     GPIO 6   → Button: STOP (active LOW, pull-up)
 *     GPIO 7   → Button: CLOSE (active LOW, pull-up)
 *     GPIO 4   → Buzzer (passive piezo)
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
#include "esp_timer.h"

/* Hardware drivers */
#include "relay.h"
#include "button.h"
#include "buzzer.h"

/* Ecosystem */
#include "device_registry.h"
#include "config_store.h"
#include "message_protocol.h"
#include "provision_portal.h"

static const char* TAG = "GarageDoor";

/* ═══════════════════════════════════════════════════════════════════════
 * PINS
 * ═══════════════════════════════════════════════════════════════════════ */

#define PIN_RELAY_OPEN   GPIO_NUM_16
#define PIN_RELAY_CLOSE  GPIO_NUM_17
#define PIN_REED_OPEN    GPIO_NUM_18
#define PIN_REED_CLOSE   GPIO_NUM_19
#define PIN_BTN_OPEN     GPIO_NUM_5
#define PIN_BTN_STOP     GPIO_NUM_6
#define PIN_BTN_CLOSE    GPIO_NUM_7
#define PIN_BUZZER       GPIO_NUM_4

/* ═══════════════════════════════════════════════════════════════════════
 * CONSTANTS
 * ═══════════════════════════════════════════════════════════════════════ */

static constexpr uint32_t MAX_TRAVEL_MS        = 30000; /**< Safety: max motor run time. */
static constexpr uint32_t HEARTBEAT_PERIOD_MS  = 5000;  /**< Registry heartbeat interval. */
static constexpr uint32_t OFFLINE_TIMEOUT_MS   = 30000; /**< Peer considered offline after this. */
static constexpr uint32_t MOTOR_WARN_DELAY_MS  = 200;   /**< Buzzer warning before motor moves. */
static constexpr uint32_t REVERSE_PAUSE_MS     = 500;   /**< Stop→reverse settle time (TOGGLE). */
static constexpr uint32_t RESTART_DELAY_MS     = 500;   /**< Grace delay before esp_restart(). */
static constexpr uint32_t MAIN_LOOP_PERIOD_MS  = 50;    /**< Main loop poll interval. */
static constexpr uint8_t  ESPNOW_CHANNEL       = 1;     /**< Wi-Fi channel used for ESP-NOW. */
static constexpr uint8_t  FW_VERSION_MAJOR     = 2;     /**< Firmware major version. */
static constexpr uint8_t  FW_VERSION_MINOR     = 0;     /**< Firmware minor version. */

/* ═══════════════════════════════════════════════════════════════════════
 * HARDWARE OBJECTS
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * Relay: handles active-LOW inversion, boot-safe GPIO init.
 * Replaces raw gpio_config + gpio_set_level + manual inversion.
 * activeLow=true because most relay modules trigger on LOW.
 */
static Relay relay_open(PIN_RELAY_OPEN, true);
static Relay relay_close(PIN_RELAY_CLOSE, true);

/*
 * Button: 50ms debounce, edge detection.
 * Replaces raw gpio_config with pull-up.
 * Reed switches use Button class too — same electrical behavior (active LOW).
 */
static Button btn_open(PIN_BTN_OPEN);
static Button btn_stop(PIN_BTN_STOP);
static Button btn_close(PIN_BTN_CLOSE);
static Button reed_open(PIN_REED_OPEN);
static Button reed_close(PIN_REED_CLOSE);

/*
 * Buzzer: warning beep before motor starts, error sounds.
 */
static Buzzer buzzer(PIN_BUZZER);

/* ═══════════════════════════════════════════════════════════════════════
 * GARAGE STATE
 * ═══════════════════════════════════════════════════════════════════════ */

enum class GarageState : uint8_t {
    STOPPED  = 0,
    OPENING  = 1,
    CLOSING  = 2,
    OPEN     = 3,
    CLOSED   = 4,
    UNKNOWN  = 5,
};

static GarageState garage_state   = GarageState::UNKNOWN;
static int64_t     motor_start_us = 0;

/**
 * @brief Core relay control with safety interlock.
 *
 * @details NEVER allows both relays on simultaneously; turns relays OFF
 * before ON to avoid brief overlap.
 *
 * @param open_on  Energize the OPEN-direction relay.
 * @param close_on Energize the CLOSE-direction relay.
 */
static void setRelays(bool open_on, bool close_on) {
    if (open_on && close_on) {
        ESP_LOGE(TAG, "BUG: Both relays requested! Emergency stop.");
        open_on = false;
        close_on = false;
        buzzer.error();
    }

    /* Always turn OFF first, then ON — prevents brief overlap */
    if (!open_on)  relay_open.off();
    if (!close_on) relay_close.off();
    if (open_on)   relay_open.on();
    if (close_on)  relay_close.on();
}

/**
 * @brief Start opening the door (with audible pre-move warning).
 */
static void garageOpen() {
    ESP_LOGI(TAG, ">>> OPENING");
    buzzer.beep();  /* Warning beep before motor starts */
    vTaskDelay(pdMS_TO_TICKS(MOTOR_WARN_DELAY_MS));
    setRelays(true, false);
    garage_state = GarageState::OPENING;
    motor_start_us = esp_timer_get_time();
}

/**
 * @brief Start closing the door (with audible pre-move warning).
 */
static void garageClose() {
    ESP_LOGI(TAG, ">>> CLOSING");
    buzzer.beep();
    vTaskDelay(pdMS_TO_TICKS(MOTOR_WARN_DELAY_MS));
    setRelays(false, true);
    garage_state = GarageState::CLOSING;
    motor_start_us = esp_timer_get_time();
}

/**
 * @brief Kill both relays immediately and mark the door stopped.
 */
static void garageStop() {
    ESP_LOGI(TAG, ">>> STOPPED");
    setRelays(false, false);
    garage_state = GarageState::STOPPED;
    motor_start_us = 0;
}

/**
 * @brief Broadcast the current door state to the ecosystem.
 */
static void reportState() {
    uint8_t s = (uint8_t)garage_state;
    MessageProtocol::instance().broadcastState(CmdId::REPORT_DOOR_STATE, &s, 1);
}

/* ═══════════════════════════════════════════════════════════════════════
 * SAFETY CHECKS (called every loop iteration)
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Per-loop safety checks: travel timeout + reed limit switches.
 */
static void checkSafety() {
    /* Auto-stop on travel timeout */
    if (motor_start_us > 0) {
        int64_t elapsed = esp_timer_get_time() - motor_start_us;
        if (elapsed > (int64_t)MAX_TRAVEL_MS * 1000LL) {
            ESP_LOGW(TAG, "Safety timeout! Auto-stop.");
            buzzer.alarm();
            garageStop();
            reportState();
            return;
        }
    }

    /* Reed switch limit detection.
     * Reed switches are wired as buttons — isPressed() = magnet detected = limit reached. */
    if (garage_state == GarageState::OPENING && reed_open.isPressed()) {
        ESP_LOGI(TAG, "Fully OPEN (reed)");
        garageStop();
        garage_state = GarageState::OPEN;
        buzzer.success();
        reportState();
    }
    if (garage_state == GarageState::CLOSING && reed_close.isPressed()) {
        ESP_LOGI(TAG, "Fully CLOSED (reed)");
        garageStop();
        garage_state = GarageState::CLOSED;
        buzzer.success();
        reportState();
    }
}

/* ═══════════════════════════════════════════════════════════════════════
 * PHYSICAL BUTTON HANDLING
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Handle wall-mount OPEN / STOP / CLOSE button presses.
 */
static void handleButtons() {
    if (btn_open.wasPressed()) {
        ESP_LOGI(TAG, "Wall button: OPEN");
        buzzer.click();
        garageOpen();
        reportState();
    }
    if (btn_stop.wasPressed()) {
        ESP_LOGI(TAG, "Wall button: STOP");
        buzzer.click();
        garageStop();
        reportState();
    }
    if (btn_close.wasPressed()) {
        ESP_LOGI(TAG, "Wall button: CLOSE");
        buzzer.click();
        garageClose();
        reportState();
    }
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
        case CmdId::GARAGE_OPEN:
            garageOpen();
            reportState();
            return AckStatus::OK;

        case CmdId::GARAGE_CLOSE:
            garageClose();
            reportState();
            return AckStatus::OK;

        case CmdId::GARAGE_STOP:
            garageStop();
            reportState();
            return AckStatus::OK;

        case CmdId::TOGGLE:
            /* Smart toggle: opening/open → close, closing/closed → open */
            if (garage_state == GarageState::OPEN ||
                garage_state == GarageState::OPENING) {
                garageStop();
                vTaskDelay(pdMS_TO_TICKS(REVERSE_PAUSE_MS));
                garageClose();
            } else {
                garageStop();
                vTaskDelay(pdMS_TO_TICKS(REVERSE_PAUSE_MS));
                garageOpen();
            }
            reportState();
            return AckStatus::OK;

        case CmdId::OFF:
            /* OFF = emergency stop */
            garageStop();
            reportState();
            return AckStatus::OK;

        case CmdId::PING:
            return AckStatus::OK;

        case CmdId::IDENTIFY:
            buzzer.chirp();
            return AckStatus::OK;

        case CmdId::REBOOT:
            garageStop();
            buzzer.beep();
            vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
            esp_restart();
            return AckStatus::OK;

        case CmdId::FACTORY_RESET:
            garageStop();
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
 */
static void onQuery(CmdId query, const uint8_t src[6], uint16_t seq) {
    if (query == CmdId::GET_STATE) {
        uint8_t s = (uint8_t)garage_state;
        MessageProtocol::instance().sendStateTo(src, CmdId::REPORT_DOOR_STATE, seq, &s, 1);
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
    ESP_LOGI(TAG, "║     GARAGE DOOR CONTROLLER v2.0           ║");
    ESP_LOGI(TAG, "║     Relay×2 + Button×3 + Buzzer           ║");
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
        cfg.setString(ConfigKeys::DEVICE_NAME, "Garage Door");
        cfg.setU8(ConfigKeys::DEVICE_ROLE, (uint8_t)DeviceRole::GARAGE);
        cfg.setU8(ConfigKeys::GROUP_ID, 1);
        cfg.setU8(ConfigKeys::FW_MAJOR, FW_VERSION_MAJOR);
        cfg.setU8(ConfigKeys::FW_MINOR, FW_VERSION_MINOR);
        cfg.setU8(ConfigKeys::TRANSPORTS, TRANSPORT_ESPNOW);
        cfg.setU32(ConfigKeys::HEARTBEAT_MS, HEARTBEAT_PERIOD_MS);
        cfg.setBool(ConfigKeys::CONFIGURED, true);
    }

    char name[32];
    cfg.getString(ConfigKeys::DEVICE_NAME, name, sizeof(name), "Garage Door");

    /* ── Hardware init ─────────────────────────────────────────────── */

    /* Relays: init sets GPIO to OFF state before configuring as output (boot safe) */
    relay_open.init();
    relay_close.init();
    ESP_LOGI(TAG, "Relays OK (OPEN=GPIO%d, CLOSE=GPIO%d)", PIN_RELAY_OPEN, PIN_RELAY_CLOSE);

    /* Buttons: wall-mount OPEN/STOP/CLOSE */
    btn_open.init();
    btn_stop.init();
    btn_close.init();
    ESP_LOGI(TAG, "Buttons OK (OPEN=%d STOP=%d CLOSE=%d)", PIN_BTN_OPEN, PIN_BTN_STOP, PIN_BTN_CLOSE);

    /* Reed switches: wired as buttons (active LOW with pull-up) */
    reed_open.init();
    reed_close.init();
    ESP_LOGI(TAG, "Reed switches OK (OPEN=%d CLOSE=%d)", PIN_REED_OPEN, PIN_REED_CLOSE);

    /* Buzzer */
    buzzer.init();
    ESP_LOGI(TAG, "Buzzer OK (GPIO%d)", PIN_BUZZER);

    /* Determine initial state from reed switches */
    reed_open.update();
    reed_close.update();
    if (reed_open.isPressed())      garage_state = GarageState::OPEN;
    else if (reed_close.isPressed()) garage_state = GarageState::CLOSED;
    else                             garage_state = GarageState::UNKNOWN;
    ESP_LOGI(TAG, "Initial state: %d", (int)garage_state);

    /* ── Provisioning ──────────────────────────────────────────────── */
    ProvisionPortal& portal = ProvisionPortal::instance();
    if (portal.needsProvisioning()) {
        buzzer.chirp();
        portal.begin(DeviceRole::GARAGE);
    }

    /* ── Network ───────────────────────────────────────────────────── */
    initESPNOW();

    DeviceRegistry& reg = DeviceRegistry::instance();
    DeviceIdentity me;
    me.role = DeviceRole::GARAGE;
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
    ESP_LOGI(TAG, "Garage Door ready.\n");

    /* ── Main Loop ─────────────────────────────────────────────────── */
    while (true) {
        /* Poll all inputs */
        btn_open.update();
        btn_stop.update();
        btn_close.update();
        reed_open.update();
        reed_close.update();

        /* Handle wall buttons */
        handleButtons();

        /* Safety: timeout + limit switches */
        checkSafety();

        vTaskDelay(pdMS_TO_TICKS(MAIN_LOOP_PERIOD_MS));
    }
}
