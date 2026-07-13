/*
 * =============================================================================
 * FILE:        main.cpp
 * PROJECT:     Room Controller (Sub-Controller)
 * AUTHOR:      AbedX69
 * VERSION:     2.0.0
 * PLATFORM:    ESP32-S3 WROOM
 * =============================================================================
 *
 * Wall-mounted room control panel: 5 displays + 7 inputs.
 *
 * HARDWARE:
 *   GC9A01  240×240 circular  SPI       Main room UI
 *   SSD1306 128×64  ×3        I2C(MUX)  Light/Audio/Sensor status
 *   EPaper  2.13"             SPI       Room info card (5min refresh)
 *   PCA9548A                  I2C       Mux for 3 OLEDs
 *   RotaryEncoder ×2          GPIO(ISR) Brightness + Volume
 *   Button ×5                 GPIO      3 scene presets + all-off + mute
 *   Buzzer                    LEDC      Audio feedback
 *
 * LAYOUT:
 *   ┌─────────────────────────────────────────────┐
 *   │  [SSD1306-A]    ┌─────────┐   [SSD1306-B]  │
 *   │   Light ☀       │ GC9A01  │    Audio ♪      │
 *   │  (ENC-1 knob)   │ 240×240 │   (ENC-2 knob) │
 *   │                 └─────────┘                 │
 *   │  [BTN1] [BTN2] [BTN3] [BTN4] [BTN5]       │
 *   │  [SSD1306-C]      ┌────────────────────┐   │
 *   │   Sensors          │    E-PAPER 2.13"   │   │
 *   │                    └────────────────────┘   │
 *   └─────────────────────────────────────────────┘
 *
 * PINS (ESP32-S3 WROOM):
 *   SPI: MOSI=11 SCK=12 MISO=13
 *     GC9A01:  CS=10 DC=46 RST=45
 *     EPaper:  CS=14 DC=21 RST=47 BUSY=48
 *   I2C: SDA=15 SCL=16 MUX=0x70
 *     CH0=Light CH1=Audio CH2=Sensor
 *   ENC1: A=39 B=40 SW=38   ENC2: A=41 B=42 SW=37
 *   BTN: S1=1 S2=2 S3=4 ALLOFF=8 MUTE=9
 *   BUZZER: 5
 * =============================================================================
 */

#include <cstdio>
#include <cstring>
#include <cmath>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"

/* Hardware drivers */
#include "gc9a01.h"
#include "epaper.h"
#include "ssd1306.h"
#include "pca9548a.h"
#include "encoder.h"
#include "button.h"
#include "buzzer.h"

/* Ecosystem */
#include "device_registry.h"
#include "config_store.h"
#include "message_protocol.h"
#include "room_registry.h"
#include "scene_engine.h"

static const char* TAG = "RoomCtrl";

/* ═══════════════════════════════════════════════════════════════════════
 * PINS
 * ═══════════════════════════════════════════════════════════════════════ */

#define PIN_SPI_MOSI    GPIO_NUM_11
#define PIN_SPI_SCK     GPIO_NUM_12
#define PIN_SPI_MISO    GPIO_NUM_13

#define PIN_GC_CS       GPIO_NUM_10
#define PIN_GC_DC       GPIO_NUM_46
#define PIN_GC_RST      GPIO_NUM_45

#define PIN_EP_CS       GPIO_NUM_14
#define PIN_EP_DC       GPIO_NUM_21
#define PIN_EP_RST      GPIO_NUM_47
#define PIN_EP_BUSY     GPIO_NUM_48

#define PIN_I2C_SDA     GPIO_NUM_15
#define PIN_I2C_SCL     GPIO_NUM_16

#define PIN_ENC1_CLK    GPIO_NUM_39
#define PIN_ENC1_DT     GPIO_NUM_40
#define PIN_ENC1_SW     GPIO_NUM_38
#define PIN_ENC2_CLK    GPIO_NUM_41
#define PIN_ENC2_DT     GPIO_NUM_42
#define PIN_ENC2_SW     GPIO_NUM_37

#define PIN_BTN_S1      GPIO_NUM_1
#define PIN_BTN_S2      GPIO_NUM_2
#define PIN_BTN_S3      GPIO_NUM_4
#define PIN_BTN_ALLOFF  GPIO_NUM_8
#define PIN_BTN_MUTE    GPIO_NUM_9

#define PIN_BUZZER      GPIO_NUM_5

/* ═══════════════════════════════════════════════════════════════════════
 * HARDWARE OBJECTS
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * GC9A01: 240×240 circular TFT. Handles SPI init, rotation, RGB565 drawing.
 * Replaces ~150 lines of inline SPI commands + init sequence.
 */
static GC9A01 gc(PIN_SPI_MOSI, PIN_SPI_MISO, PIN_SPI_SCK,
                  PIN_GC_CS, PIN_GC_DC, PIN_GC_RST);

/*
 * EPaper: 2.13" B/W/R. Handles frame buffers, slow refresh, sleep.
 * Replaces inline SPI busy-wait + command sequences.
 */
static EPaper epaper(PIN_SPI_MOSI, PIN_SPI_SCK, PIN_EP_CS,
                      PIN_EP_DC, PIN_EP_RST, PIN_EP_BUSY);

/*
 * PCA9548A: I2C mux for 3 SSD1306 OLEDs at same address.
 * Replaces raw i2c_master_transmit mux byte writes.
 */
static PCA9548A mux(PIN_I2C_SDA, PIN_I2C_SCL);

/*
 * SSD1306: Single instance, re-used per mux channel.
 * Replaces ~100 lines of inline I2C commands + framebuffer + font renderer.
 */
static SSD1306 oled(PIN_I2C_SDA, PIN_I2C_SCL);

/*
 * RotaryEncoder: ISR-based quadrature decoding with button.
 * Replaces raw GPIO ISR + volatile position + manual quadrature decode.
 */
static RotaryEncoder enc_bright(PIN_ENC1_CLK, PIN_ENC1_DT, PIN_ENC1_SW);
static RotaryEncoder enc_volume(PIN_ENC2_CLK, PIN_ENC2_DT, PIN_ENC2_SW);

/*
 * Button: 50ms debounce, wasPressed() edge detection.
 * Replaces raw gpio_config + polling with no debounce.
 */
static Button btn_s1(PIN_BTN_S1);
static Button btn_s2(PIN_BTN_S2);
static Button btn_s3(PIN_BTN_S3);
static Button btn_alloff(PIN_BTN_ALLOFF);
static Button btn_mute(PIN_BTN_MUTE);

/*
 * Buzzer: click/beep/success presets on LEDC.
 */
static Buzzer buzzer(PIN_BUZZER);

/* ═══════════════════════════════════════════════════════════════════════
 * STATE
 * ═══════════════════════════════════════════════════════════════════════ */

static bool     light_on    = false;
static uint8_t  light_level = 128;
static bool     audio_muted = false;
static uint8_t  audio_vol   = 50;
static float    sensor_temp = 0.0f;
static float    sensor_hum  = 0.0f;

static char     room_name[32] = "Room";
static uint8_t  room_devices  = 0;
static uint8_t  room_online   = 0;

/* Encoder tracking */
static int32_t last_enc_bright = 128;
static int32_t last_enc_vol    = 50;

/* E-Paper refresh */
static int64_t last_epaper_us = 0;
#define EPAPER_INTERVAL_US (300000000LL)

/* OLED init tracking */
enum OledCh : uint8_t { CH_LIGHT=0, CH_AUDIO=1, CH_SENSOR=2 };
static bool oled_ready[3] = {};

/* GC9A01 colors (RGB565) */
#define COL_BG      0x0000
#define COL_FG      0xFFFF
#define COL_ACCENT  0x07E0
#define COL_WARN    0xF800
#define COL_DIM     0x4208

/* ═══════════════════════════════════════════════════════════════════════
 * OLED HELPERS (via PCA9548A mux → SSD1306)
 * ═══════════════════════════════════════════════════════════════════════ */

static void oledSelect(OledCh ch) {
    mux.selectChannel(ch);
    if (!oled_ready[ch]) {
        oled.init();
        oled_ready[ch] = true;
    }
}

/* ── Light OLED ─────────────────────────────────────────────────────── */

static void updateOLED_Light() {
    oledSelect(CH_LIGHT);
    oled.clear();

    oled.drawString(0, 0, "LIGHT", true);
    oled.drawString(0, 12, light_on ? "ON" : "OFF", true);

    char buf[20];
    int pct = light_level * 100 / 255;
    snprintf(buf, sizeof(buf), "%d%%", pct);
    oled.drawString(0, 26, buf, true);

    /* Brightness bar */
    oled.drawRect(0, 42, 128, 12, true);
    int fill = light_level * 124 / 255;
    oled.fillRect(2, 44, fill, 8, true);

    oled.update();
}

/* ── Audio OLED ─────────────────────────────────────────────────────── */

static void updateOLED_Audio() {
    oledSelect(CH_AUDIO);
    oled.clear();

    oled.drawString(0, 0, "AUDIO", true);
    oled.drawString(0, 12, audio_muted ? "MUTED" : "ACTIVE", true);

    char buf[20];
    snprintf(buf, sizeof(buf), "Vol: %d%%", audio_vol);
    oled.drawString(0, 26, buf, true);

    /* Volume bar */
    oled.drawRect(0, 42, 128, 12, true);
    int fill = audio_vol * 124 / 100;
    oled.fillRect(2, 44, fill, 8, true);

    oled.update();
}

/* ── Sensor OLED ────────────────────────────────────────────────────── */

static void updateOLED_Sensor() {
    oledSelect(CH_SENSOR);
    oled.clear();

    oled.drawString(0, 0, "SENSORS", true);

    char buf[24];
    snprintf(buf, sizeof(buf), "%.1f C", sensor_temp);
    oled.drawString(0, 18, buf, true);

    snprintf(buf, sizeof(buf), "%.0f%% hum", sensor_hum);
    oled.drawString(0, 34, buf, true);

    /* Temp indicator bar */
    oled.drawRect(0, 50, 128, 10, true);
    int tw = (int)(sensor_temp * 124.0f / 50.0f);
    if (tw < 0) tw = 0; if (tw > 124) tw = 124;
    oled.fillRect(2, 52, tw, 6, true);

    oled.update();
}

/* ═══════════════════════════════════════════════════════════════════════
 * GC9A01 MAIN UI (240×240 circular display)
 * ═══════════════════════════════════════════════════════════════════════ */

static void drawGC_RoomUI() {
    gc.fillScreen(COL_BG);

    /* Room name (centered at top) */
    int name_x = 120 - strlen(room_name) * 4;
    gc.drawString(name_x, 10, room_name, COL_FG, 2);

    /* Device count */
    char buf[32];
    snprintf(buf, sizeof(buf), "%d/%d online", room_online, room_devices);
    gc.drawString(60, 40, buf, COL_DIM, 1);

    /* Circular light indicator */
    if (light_on) {
        gc.fillCircle(120, 100, 35, COL_ACCENT);
        snprintf(buf, sizeof(buf), "%d%%", light_level * 100 / 255);
        gc.drawString(105, 95, buf, COL_BG, 2);
    } else {
        gc.drawCircle(120, 100, 35, COL_DIM);
        gc.drawString(105, 95, "OFF", COL_DIM, 2);
    }

    /* Temperature reading */
    snprintf(buf, sizeof(buf), "%.1f C", sensor_temp);
    gc.drawString(80, 155, buf, COL_FG, 2);

    /* Volume arc indicator */
    snprintf(buf, sizeof(buf), "Vol %d%%", audio_vol);
    gc.drawString(80, 185, buf, audio_muted ? COL_WARN : COL_FG, 1);

    /* Status dot */
    uint16_t status_col = room_online > 0 ? COL_ACCENT : COL_WARN;
    gc.fillCircle(120, 220, 6, status_col);
}

/* ═══════════════════════════════════════════════════════════════════════
 * E-PAPER — Room info card (5 min refresh)
 * ═══════════════════════════════════════════════════════════════════════ */

static void updateEPaper() {
    ESP_LOGI(TAG, "E-paper refresh...");
    epaper.clear(EPAPER_WHITE);
    epaper.setRotation(1);

    epaper.drawString(5, 5, room_name, EPAPER_BLACK, 2);
    epaper.drawHLine(5, 22, 240, EPAPER_BLACK);

    char buf[48];
    snprintf(buf, sizeof(buf), "Devices: %d/%d", room_online, room_devices);
    epaper.drawString(5, 30, buf, EPAPER_BLACK, 1);

    snprintf(buf, sizeof(buf), "Light: %s %d%%",
             light_on ? "ON" : "OFF", light_level * 100 / 255);
    epaper.drawString(5, 45, buf, EPAPER_BLACK, 1);

    snprintf(buf, sizeof(buf), "%.1fC  %.0f%%", sensor_temp, sensor_hum);
    epaper.drawString(5, 60, buf, EPAPER_BLACK, 1);

    snprintf(buf, sizeof(buf), "Vol: %s %d%%",
             audio_muted ? "MUTE" : "ON", audio_vol);
    epaper.drawString(5, 75, buf, EPAPER_BLACK, 1);

    if (sensor_temp > 35.0f)
        epaper.drawString(5, 95, "HOT!", EPAPER_RED, 2);

    epaper.update();
    epaper.sleep();
    last_epaper_us = esp_timer_get_time();
}

/* ═══════════════════════════════════════════════════════════════════════
 * INPUT HANDLING
 * ═══════════════════════════════════════════════════════════════════════ */

static void pollInputs() {
    btn_s1.update(); btn_s2.update(); btn_s3.update();
    btn_alloff.update(); btn_mute.update();
}

static void handleButtons() {
    /* Scene presets */
    if (btn_s1.wasPressed()) {
        buzzer.click();
        SceneEngine::instance().triggerScene(0);
        ESP_LOGI(TAG, "Scene 1");
    }
    if (btn_s2.wasPressed()) {
        buzzer.click();
        SceneEngine::instance().triggerScene(1);
        ESP_LOGI(TAG, "Scene 2");
    }
    if (btn_s3.wasPressed()) {
        buzzer.click();
        SceneEngine::instance().triggerScene(2);
        ESP_LOGI(TAG, "Scene 3");
    }

    /* All OFF (room only) */
    if (btn_alloff.wasPressed()) {
        buzzer.beep();
        MessageProtocol::instance().broadcastCommand(CmdId::OFF);
        light_on = false;
        ESP_LOGW(TAG, "Room ALL OFF");
    }

    /* Mute toggle */
    if (btn_mute.wasPressed()) {
        audio_muted = !audio_muted;
        buzzer.click();
        ESP_LOGI(TAG, "Audio %s", audio_muted ? "MUTED" : "unmuted");
    }
}

static void handleEncoders() {
    /* Encoder 1: brightness */
    int32_t pos1 = enc_bright.getPosition();
    int32_t delta1 = pos1 - last_enc_bright;
    if (delta1 != 0) {
        last_enc_bright = pos1;
        int new_lvl = light_level + delta1 * 5;
        if (new_lvl < 0) new_lvl = 0;
        if (new_lvl > 255) new_lvl = 255;
        light_level = (uint8_t)new_lvl;

        /* Send to light device */
        const DeviceEntry* light = DeviceRegistry::instance().findByRole(DeviceRole::LIGHT);
        if (light && light->online) {
            MessageProtocol::instance().sendCommand(
                light->mac, CmdId::SET_LEVEL, &light_level, 1);
        }
    }

    /* Encoder 1 push: toggle light */
    if (enc_bright.wasButtonPressed()) {
        buzzer.click();
        light_on = !light_on;
        const DeviceEntry* light = DeviceRegistry::instance().findByRole(DeviceRole::LIGHT);
        if (light && light->online)
            MessageProtocol::instance().sendCommand(light->mac, CmdId::TOGGLE);
    }

    /* Encoder 2: volume */
    int32_t pos2 = enc_volume.getPosition();
    int32_t delta2 = pos2 - last_enc_vol;
    if (delta2 != 0) {
        last_enc_vol = pos2;
        int new_vol = audio_vol + delta2 * 2;
        if (new_vol < 0) new_vol = 0;
        if (new_vol > 100) new_vol = 100;
        audio_vol = (uint8_t)new_vol;
    }

    /* Encoder 2 push: mute toggle */
    if (enc_volume.wasButtonPressed()) {
        audio_muted = !audio_muted;
        buzzer.click();
    }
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
 * STATE HANDLERS (from network)
 * ═══════════════════════════════════════════════════════════════════════ */

static AckStatus onCommand(CmdId cmd, const uint8_t* payload,
                             uint8_t len, const uint8_t src[6]) {
    switch (cmd) {
        case CmdId::PING:    return AckStatus::OK;
        case CmdId::IDENTIFY: buzzer.chirp(); return AckStatus::OK;
        case CmdId::REBOOT:
            buzzer.beep(); vTaskDelay(pdMS_TO_TICKS(500)); esp_restart();
            return AckStatus::OK;
        default: return AckStatus::UNKNOWN_CMD;
    }
}

static void onState(CmdId id, const uint8_t* payload, uint8_t len,
                      const uint8_t* src) {
    switch (id) {
        case CmdId::REPORT_TEMPERATURE:
            if (len >= 4) memcpy(&sensor_temp, payload, 4); break;
        case CmdId::REPORT_HUMIDITY:
            if (len >= 4) memcpy(&sensor_hum, payload, 4); break;
        case CmdId::REPORT_LIGHT_STATE:
            if (len >= 2) { light_on = payload[0]; light_level = payload[1]; } break;
        default: break;
    }
}

static void onRegistryEvent(const RegistryEventInfo* info) {
    if (!info || !info->device) return;
    if (info->event == RegistryEvent::DEVICE_JOINED)
        ESP_LOGI(TAG, "\"%s\" joined", info->device->name);
}

/* ═══════════════════════════════════════════════════════════════════════
 * MAIN
 * ═══════════════════════════════════════════════════════════════════════ */

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "╔══════════════════════════════════════════════╗");
    ESP_LOGI(TAG, "║     ROOM CONTROLLER v2.0                      ║");
    ESP_LOGI(TAG, "║     GC9A01 + EPaper + 3xSSD1306 + PCA9548A    ║");
    ESP_LOGI(TAG, "║     2xEncoder + 5xButton + Buzzer              ║");
    ESP_LOGI(TAG, "╚══════════════════════════════════════════════╝");

    /* NVS */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase(); nvs_flash_init();
    }

    ConfigStore& cfg = ConfigStore::instance();
    cfg.begin();

    if (!cfg.getBool(ConfigKeys::CONFIGURED, false)) {
        cfg.setString(ConfigKeys::DEVICE_NAME, "Room Panel");
        cfg.setU8(ConfigKeys::DEVICE_ROLE, (uint8_t)DeviceRole::SUB_CONTROLLER);
        cfg.setU8(ConfigKeys::FW_MAJOR, 2);
        cfg.setU8(ConfigKeys::FW_MINOR, 0);
        cfg.setU8(ConfigKeys::TRANSPORTS, TRANSPORT_ESPNOW);
        cfg.setU32(ConfigKeys::HEARTBEAT_MS, 5000);
        cfg.setBool(ConfigKeys::CONFIGURED, true);
    }

    char name[32];
    cfg.getString(ConfigKeys::DEVICE_NAME, name, sizeof(name), "Room Panel");
    cfg.getString("room_name", room_name, sizeof(room_name), "Room");

    /* ── Hardware init ─────────────────────────────────────────────── */

    /* GC9A01 circular display */
    gc.init();
    gc.setRotation(0);
    gc.fillScreen(COL_BG);
    ESP_LOGI(TAG, "GC9A01 OK");

    /* EPaper */
    epaper.init();
    ESP_LOGI(TAG, "EPaper OK");

    /* PCA9548A I2C mux */
    mux.init();
    ESP_LOGI(TAG, "PCA9548A OK");

    /* SSD1306 OLEDs (init on first use) */
    ESP_LOGI(TAG, "SSD1306 x3 ready");

    /* Encoders */
    enc_bright.init();
    enc_volume.init();
    ESP_LOGI(TAG, "Encoders OK");

    /* Buttons */
    btn_s1.init(); btn_s2.init(); btn_s3.init();
    btn_alloff.init(); btn_mute.init();
    ESP_LOGI(TAG, "Buttons x5 OK");

    /* Buzzer */
    buzzer.init();
    buzzer.success();
    ESP_LOGI(TAG, "Buzzer OK");

    /* ── Network ───────────────────────────────────────────────────── */
    initESPNOW();

    DeviceRegistry& reg = DeviceRegistry::instance();
    DeviceIdentity me;
    me.role = DeviceRole::SUB_CONTROLLER;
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
    msg.setStateHandler(onState);

    /* ── Initial display updates ──────────────────────────────────── */
    drawGC_RoomUI();
    updateOLED_Light();
    updateOLED_Audio();
    updateOLED_Sensor();
    updateEPaper();

    ESP_LOGI(TAG, "Room Controller ready.\n");

    /* ── Main Loop ─────────────────────────────────────────────────── */
    uint32_t loop = 0;

    while (true) {
        pollInputs();
        handleButtons();
        handleEncoders();

        /* Update OLEDs */
        if (loop % 10 == 0) {
            updateOLED_Light();
            updateOLED_Audio();
        }
        if (loop % 30 == 0) {
            updateOLED_Sensor();
        }

        /* Update GC9A01 main UI */
        if (loop % 5 == 0) {
            drawGC_RoomUI();
        }

        /* E-Paper refresh every 5 min */
        if (esp_timer_get_time() - last_epaper_us > EPAPER_INTERVAL_US) {
            updateEPaper();
        }

        /* Ecosystem ticks */
        DeviceRegistry::instance().update();
        SceneEngine::instance().update();

        loop++;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
