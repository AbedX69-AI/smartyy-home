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
#include "automation.h"
#include "config_store.h"
#include "device_directory.h"
#include "device_runtime.h"
#include "heartbeat.h"
#include "protocol.h"
#include "protocol_packet.h"
#include "room_controller.h"
#include "room_directory.h"
#include "room_modes.h"

static const char* TAG = "RoomCtrl";

/* ═══════════════════════════════════════════════════════════════════════
 * CONSTANTS
 * ═══════════════════════════════════════════════════════════════════════ */

static constexpr uint8_t LEVEL_MAX            = 255; /**< Full brightness (8-bit). */
static constexpr uint8_t VOLUME_MAX           = 100; /**< Volume upper bound (%). */
static constexpr int BRIGHTNESS_STEP          = 5;   /**< Level change per encoder detent. */
static constexpr int VOLUME_STEP              = 2;   /**< Volume change per encoder detent. */
static constexpr uint32_t RESTART_DELAY_MS    = 500; /**< Grace delay before esp_restart(). */
static constexpr uint32_t MAIN_LOOP_PERIOD_MS = 100; /**< Main loop poll interval. */
static constexpr uint32_t OLED_FAST_EVERY = 10;    /**< Light/Audio OLED refresh cadence (loops). */
static constexpr uint32_t OLED_SLOW_EVERY = 30;    /**< Sensor OLED refresh cadence (loops). */
static constexpr uint32_t GC_UI_EVERY     = 5;     /**< GC9A01 UI refresh cadence (loops). */
static constexpr float HOT_TEMP_C         = 35.0f; /**< E-paper "HOT!" warning threshold. */
static constexpr uint8_t ESPNOW_CHANNEL   = 1;     /**< Wi-Fi channel used for ESP-NOW. */
static constexpr uint16_t FW_VERSION      = 0x0200; /**< 2.0 */
static constexpr uint8_t HW_REVISION      = 1;

/* ═══════════════════════════════════════════════════════════════════════
 * PINS
 * ═══════════════════════════════════════════════════════════════════════ */

#define PIN_SPI_MOSI GPIO_NUM_11
#define PIN_SPI_SCK  GPIO_NUM_12
#define PIN_SPI_MISO GPIO_NUM_13

#define PIN_GC_CS  GPIO_NUM_10
#define PIN_GC_DC  GPIO_NUM_46
#define PIN_GC_RST GPIO_NUM_45

#define PIN_EP_CS   GPIO_NUM_14
#define PIN_EP_DC   GPIO_NUM_21
#define PIN_EP_RST  GPIO_NUM_47
#define PIN_EP_BUSY GPIO_NUM_48

#define PIN_I2C_SDA GPIO_NUM_15
#define PIN_I2C_SCL GPIO_NUM_16

#define PIN_ENC1_CLK GPIO_NUM_39
#define PIN_ENC1_DT  GPIO_NUM_40
#define PIN_ENC1_SW  GPIO_NUM_38
#define PIN_ENC2_CLK GPIO_NUM_41
#define PIN_ENC2_DT  GPIO_NUM_42
#define PIN_ENC2_SW  GPIO_NUM_37

#define PIN_BTN_S1     GPIO_NUM_1
#define PIN_BTN_S2     GPIO_NUM_2
#define PIN_BTN_S3     GPIO_NUM_4
#define PIN_BTN_ALLOFF GPIO_NUM_8
#define PIN_BTN_MUTE   GPIO_NUM_9

#define PIN_BUZZER GPIO_NUM_5

/* ═══════════════════════════════════════════════════════════════════════
 * HARDWARE OBJECTS
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * GC9A01: 240×240 circular TFT. Handles SPI init, rotation, RGB565 drawing.
 * Replaces ~150 lines of inline SPI commands + init sequence.
 */
static GC9A01 gc(PIN_SPI_MOSI, PIN_SPI_MISO, PIN_SPI_SCK, PIN_GC_CS, PIN_GC_DC, PIN_GC_RST);

/*
 * EPaper: 2.13" B/W/R. Handles frame buffers, slow refresh, sleep.
 * Replaces inline SPI busy-wait + command sequences.
 */
static EPaper epaper(PIN_SPI_MOSI, PIN_SPI_SCK, PIN_EP_CS, PIN_EP_DC, PIN_EP_RST, PIN_EP_BUSY);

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

static bool light_on       = false;
static uint8_t light_level = 128;
static bool audio_muted    = false;
static uint8_t audio_vol   = 50;
static float sensor_temp   = 0.0f;
static float sensor_hum    = 0.0f;

static char room_name[32]   = "Room";
static uint8_t room_devices = 0;
static uint8_t room_online  = 0;

/* Encoder tracking */
static int32_t last_enc_bright = 128;
static int32_t last_enc_vol    = 50;

/* E-Paper refresh */
static int64_t last_epaper_us               = 0;
static constexpr int64_t EPAPER_INTERVAL_US = 300000000LL; /**< 5 min between e-paper refreshes. */

/* OLED init tracking */
enum OledCh : uint8_t { CH_LIGHT = 0, CH_AUDIO = 1, CH_SENSOR = 2 };
static bool oled_ready[3] = {};

/* GC9A01 colors (RGB565) */
#define COL_BG     0x0000
#define COL_FG     0xFFFF
#define COL_ACCENT 0x07E0
#define COL_WARN   0xF800
#define COL_DIM    0x4208

/* ═══════════════════════════════════════════════════════════════════════
 * OLED HELPERS (via PCA9548A mux → SSD1306)
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Route the shared SSD1306 driver to a mux channel (lazy init).
 */
static void oledSelect(OledCh ch) {
    mux.selectChannel(ch);
    if (!oled_ready[ch]) {
        oled.init();
        oled_ready[ch] = true;
    }
}

/* ── Light OLED ─────────────────────────────────────────────────────── */

/**
 * @brief Render light status (state, %, brightness bar) on OLED A.
 */
static void updateOLED_Light() {
    oledSelect(CH_LIGHT);
    oled.clear();

    oled.drawString(0, 0, "LIGHT", true);
    oled.drawString(0, 12, light_on ? "ON" : "OFF", true);

    char buf[20];
    int pct = light_level * 100 / LEVEL_MAX;
    snprintf(buf, sizeof(buf), "%d%%", pct);
    oled.drawString(0, 26, buf, true);

    /* Brightness bar */
    oled.drawRect(0, 42, 128, 12, true);
    int fill = light_level * 124 / LEVEL_MAX;
    oled.fillRect(2, 44, fill, 8, true);

    oled.update();
}

/* ── Audio OLED ─────────────────────────────────────────────────────── */

/**
 * @brief Render audio status (mute, volume bar) on OLED B.
 */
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
    int fill = audio_vol * 124 / VOLUME_MAX;
    oled.fillRect(2, 44, fill, 8, true);

    oled.update();
}

/* ── Sensor OLED ────────────────────────────────────────────────────── */

/**
 * @brief Render temperature/humidity readings on OLED C.
 */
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
    if (tw < 0)
        tw = 0;
    if (tw > 124)
        tw = 124;
    oled.fillRect(2, 52, tw, 6, true);

    oled.update();
}

/* ═══════════════════════════════════════════════════════════════════════
 * GC9A01 MAIN UI (240×240 circular display)
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Render the main room UI on the GC9A01 circular display.
 */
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
        snprintf(buf, sizeof(buf), "%d%%", light_level * 100 / LEVEL_MAX);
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

/**
 * @brief Redraw the e-paper room info card, then put the panel to sleep.
 */
static void updateEPaper() {
    ESP_LOGI(TAG, "E-paper refresh...");
    epaper.clear(EPAPER_WHITE);
    epaper.setRotation(1);

    epaper.drawString(5, 5, room_name, EPAPER_BLACK, 2);
    epaper.drawHLine(5, 22, 240, EPAPER_BLACK);

    char buf[48];
    snprintf(buf, sizeof(buf), "Devices: %d/%d", room_online, room_devices);
    epaper.drawString(5, 30, buf, EPAPER_BLACK, 1);

    snprintf(buf, sizeof(buf), "Light: %s %d%%", light_on ? "ON" : "OFF",
             light_level * 100 / LEVEL_MAX);
    epaper.drawString(5, 45, buf, EPAPER_BLACK, 1);

    snprintf(buf, sizeof(buf), "%.1fC  %.0f%%", sensor_temp, sensor_hum);
    epaper.drawString(5, 60, buf, EPAPER_BLACK, 1);

    snprintf(buf, sizeof(buf), "Vol: %s %d%%", audio_muted ? "MUTE" : "ON", audio_vol);
    epaper.drawString(5, 75, buf, EPAPER_BLACK, 1);

    if (sensor_temp > HOT_TEMP_C)
        epaper.drawString(5, 95, "HOT!", EPAPER_RED, 2);

    epaper.update();
    epaper.sleep();
    last_epaper_us = esp_timer_get_time();
}

/* ═══════════════════════════════════════════════════════════════════════
 * INPUT HANDLING
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Debounce-poll all five panel buttons.
 */
static void pollInputs() {
    btn_s1.update();
    btn_s2.update();
    btn_s3.update();
    btn_alloff.update();
    btn_mute.update();
}

/**
 * @brief Handle scene / all-off / mute button presses.
 */
static void handleButtons() {
    /*
     * The three scene buttons apply the room's built-in modes. v1 called them
     * "scenes" and addressed them by array index; v2 modes are named, stored
     * per room, and support override and snap-back.
     */
    struct {
        Button& btn;
        uint16_t mode;
        const char* label;
    } presets[] = {
            {btn_s1, MODE_ID_HOME, "Home"},
            {btn_s2, MODE_ID_SLEEP, "Sleep"},
            {btn_s3, MODE_ID_OUTSIDE, "Outside"},
    };
    for (auto& preset : presets) {
        if (!preset.btn.wasPressed()) {
            continue;
        }
        buzzer.click();
        uint8_t commanded = 0;
        if (ModeEngine::instance().applyMode(room_uid, preset.mode, &commanded) == ESP_OK) {
            ESP_LOGI(TAG, "mode '%s': %u devices", preset.label, commanded);
        } else {
            buzzer.error();
            ESP_LOGW(TAG, "mode '%s' is not defined for this room", preset.label);
        }
    }

    /* All OFF: the room's own devices only, never the whole house. */
    if (btn_alloff.wasPressed()) {
        buzzer.beep();
        uint8_t off = 0;
        DeviceDirectory::instance().forEachInRoom(room_uid, [&](const DeviceEntry& d) {
            if (!d.isOnline() || !modeTypeIsControllable(d.type)) {
                return true;
            }
            uint8_t fn = 0;
            switch (d.type) {
                case DeviceType::LIGHT:
                    fn = static_cast<uint8_t>(FnLight::OFF);
                    break;
                case DeviceType::SWITCH:
                    fn = static_cast<uint8_t>(FnSwitch::OFF);
                    break;
                case DeviceType::OUTLET:
                    fn = static_cast<uint8_t>(FnOutlet::OFF);
                    break;
                case DeviceType::FAN:
                case DeviceType::HEATER:
                case DeviceType::HUMIDIFIER:
                    fn = static_cast<uint8_t>(FnFan::OFF);
                    break;
                default:
                    return true; /* a lock is not something "all off" closes */
            }
            if (Protocol::instance().send(d.uid, d.type, fn) == ESP_OK) {
                off++;
            }
            return true;
        });
        light_on = false;
        ESP_LOGW(TAG, "room all-off: %u devices", off);
    }

    /* Mute toggle */
    if (btn_mute.wasPressed()) {
        audio_muted = !audio_muted;
        buzzer.click();
        ESP_LOGI(TAG, "Audio %s", audio_muted ? "MUTED" : "unmuted");
    }
}

/**
 * @brief Translate encoder deltas into brightness / volume changes.
 */
static void handleEncoders() {
    /* Encoder 1: brightness */
    int32_t pos1   = enc_bright.getPosition();
    int32_t delta1 = pos1 - last_enc_bright;
    if (delta1 != 0) {
        last_enc_bright = pos1;
        /* Velocity-scaled: a slow turn adjusts finely, a flick crosses the
         * range. See components/hardware/encoder. */
        int new_lvl = light_level + enc_bright.scaledDelta(delta1, BRIGHTNESS_STEP);
        if (new_lvl < 0)
            new_lvl = 0;
        if (new_lvl > LEVEL_MAX)
            new_lvl = LEVEL_MAX;
        light_level = (uint8_t)new_lvl;

        const uint16_t light_uid = findRoomLight();
        if (uidIsAssignable(light_uid)) {
            Protocol::instance().send(light_uid, DeviceType::LIGHT,
                                      static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), &light_level,
                                      1);
            /* A user turning the knob is a deliberate departure from whatever
             * mode is active, so the room shows as drifted and can snap back. */
            ModeEngine::instance().noteUserCommand(
                    light_uid, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), &light_level, 1);
        }
    }

    /* Encoder 1 push: toggle light */
    if (enc_bright.wasButtonPressed()) {
        buzzer.click();
        light_on                 = !light_on;
        const uint16_t light_uid = findRoomLight();
        if (uidIsAssignable(light_uid)) {
            Protocol::instance().send(light_uid, DeviceType::LIGHT,
                                      static_cast<uint8_t>(FnLight::TOGGLE));
            ModeEngine::instance().noteUserCommand(light_uid, static_cast<uint8_t>(FnLight::TOGGLE),
                                                   nullptr, 0);
        }
    }

    /* Encoder 2: volume */
    int32_t pos2   = enc_volume.getPosition();
    int32_t delta2 = pos2 - last_enc_vol;
    if (delta2 != 0) {
        last_enc_vol = pos2;
        int new_vol  = audio_vol + delta2 * VOLUME_STEP;
        if (new_vol < 0)
            new_vol = 0;
        if (new_vol > VOLUME_MAX)
            new_vol = VOLUME_MAX;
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

static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

/* ─── Room identity ──────────────────────────────────────────────────────── */

/*
 * The room this panel owns. Allocated on first boot and kept in NVS, so the
 * panel comes back running the same room rather than creating a duplicate.
 */
static uint16_t room_uid = UID_NONE;

/** UID of the light this panel's encoder drives, or UID_BROADCAST. */
static uint16_t findRoomLight() {
    uint16_t found = UID_BROADCAST;
    DeviceDirectory::instance().forEachInRoom(room_uid, [&](const DeviceEntry& d) {
        if (d.type == DeviceType::LIGHT && d.isOnline()) {
            found = d.uid;
            return false;
        }
        return true;
    });
    return found;
}

/**
 * @brief ROOM_CONTROLLER function codes.
 *
 * Universal codes (PING, IDENTIFY, REBOOT, FACTORY_RESET, QUERY_STATE...) are
 * handled by DeviceRuntime and never reach here.
 */
static AckStatus onRoomCommand(uint16_t src_uid, uint8_t function_code, const uint8_t* params,
                               uint8_t len) {
    (void)src_uid;

    switch (static_cast<FnController>(function_code)) {
        case FnController::APPLY_MODE: {
            if (len < 2) {
                return AckStatus::BAD_PARAMS;
            }
            const uint16_t mode_id = protoGetU16(params);
            return ModeEngine::instance().applyMode(room_uid, mode_id) == ESP_OK ? AckStatus::OK
                                                                                 : AckStatus::FAIL;
        }

        case FnController::RECORD_MODE: {
            if (len < 2) {
                return AckStatus::BAD_PARAMS;
            }
            const uint16_t mode_id = protoGetU16(params);
            return ModeEngine::instance().recordMode(room_uid, mode_id, "Recorded") == ESP_OK
                           ? AckStatus::OK
                           : AckStatus::FAIL;
        }

        case FnController::CLEAR_OVERRIDES:
            ModeEngine::instance().clearOverrides(room_uid);
            return AckStatus::OK;

        case FnController::REQUEST_LIST:
            return RoomControllerAgent::instance().publishDeviceList() == ESP_OK ? AckStatus::OK
                                                                                 : AckStatus::FAIL;

        case FnController::FORWARD:
            /* Relaying is handled by RoomControllerAgent through the
             * protocol's foreign-message hook, not as an explicit command. */
            return AckStatus::NOT_SUPPORTED;
    }
    return AckStatus::UNKNOWN_FN;
}

/**
 * @brief STATE_RESPONSE payload for a ROOM_CONTROLLER.
 *
 * A panel has no controllable output of its own, so it reports what it is
 * doing: how many devices it manages and whether it is standalone.
 */
static uint8_t roomStatus(uint8_t* out, uint8_t max) {
    if (max < 3) {
        return 0;
    }
    RoomControllerAgent& rc = RoomControllerAgent::instance();
    out[0]                  = static_cast<uint8_t>(rc.localDeviceCount());
    out[1]                  = rc.isStandalone() ? 0 : 1;
    out[2]                  = light_on ? 1 : 0;
    return 3;
}

/**
 * @brief Cache state reports from the devices in this room.
 *
 * Sensor readings are float32 little-endian in v2. The v1 code memcpy'd four
 * bytes into a float and happened to work only because both ends were
 * little-endian by luck; protoGetF32() states the contract.
 */
static void onPeerState(uint16_t src_uid, DeviceType type, uint8_t function_code,
                        const uint8_t* params, uint8_t len) {
    (void)function_code;

    /* Feed the mode engine so recording a mode captures real device state. */
    ModeEngine::instance().observeState(src_uid, type, params, len);

    switch (type) {
        case DeviceType::SENSOR:
            /* [temp f32][humidity f32][motion][light] */
            if (len >= 8) {
                sensor_temp = protoGetF32(params + 0);
                sensor_hum  = protoGetF32(params + 4);
            }
            break;

        case DeviceType::LIGHT:
            /* [on, brightness, r, g, b, colour_temp] */
            if (len >= 2) {
                light_on    = params[0] != 0;
                light_level = params[1];
            }
            break;

        default:
            break;
    }
}

/** Log devices joining or leaving this room. */
static void onDirectoryEvent(DirectoryEvent event, const DeviceEntry& entry) {
    switch (event) {
        case DirectoryEvent::ADDED:
            ESP_LOGI(TAG, "\"%s\" paired into this room", entry.name);
            break;
        case DirectoryEvent::ONLINE:
            ESP_LOGI(TAG, "\"%s\" online", entry.name);
            break;
        case DirectoryEvent::OFFLINE:
            ESP_LOGW(TAG, "\"%s\" offline", entry.name);
            break;
        default:
            break;
    }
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
        nvs_flash_erase();
        nvs_flash_init();
    }

    ConfigStore& cfg = ConfigStore::instance();
    cfg.begin();

    /*
     * Only the display name is stored here now. Device type, firmware version
     * and transports moved to DeviceIdentity, which the runtime owns - keeping
     * a second copy in ConfigStore is how the two used to disagree after a
     * firmware change.
     */
    if (!cfg.getBool(ConfigKeys::CONFIGURED, false)) {
        cfg.setString(ConfigKeys::DEVICE_NAME, "Room Panel");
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
    btn_s1.init();
    btn_s2.init();
    btn_s3.init();
    btn_alloff.init();
    btn_mute.init();
    ESP_LOGI(TAG, "Buttons x5 OK");

    /* Buzzer */
    buzzer.init();
    buzzer.success();
    ESP_LOGI(TAG, "Buzzer OK");

    /* ── Network and room ──────────────────────────────────────────── */

    /*
     * DeviceRuntime brings up NVS, identity, ESP-NOW, pairing and the
     * heartbeat. This panel supplies only what makes it a room controller.
     */
    DeviceRuntimeConfig rt_cfg;
    rt_cfg.type        = DeviceType::ROOM_CONTROLLER;
    rt_cfg.fw_version  = FW_VERSION;
    rt_cfg.hw_revision = HW_REVISION;
    rt_cfg.on_command  = onRoomCommand;
    rt_cfg.status      = roomStatus;
    rt_cfg.on_identify = []() { buzzer.chirp(); };

    if (DeviceRuntime::instance().begin(rt_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "runtime failed to start - the panel still works locally");
    }

    /* Directories, modes and automation all live on this panel: a room
     * controller is the authority for its room whether or not a main
     * controller ever appears. */
    DeviceDirectory::instance().begin();
    DeviceDirectory::instance().setEventCallback(onDirectoryEvent);
    RoomDirectory::instance().begin();
    ModeEngine::instance().begin();
    AutomationEngine::instance().begin();

    /*
     * One room per panel. Reuse the stored room if there is one, so a reboot
     * does not create a duplicate and orphan every device already in it.
     */
    room_uid = DeviceIdentity::instance().roomUid();
    if (!uidIsAssignable(room_uid)) {
        room_uid = RoomDirectory::instance().create(name);
        DeviceIdentity::instance().setRoomUid(room_uid);
        ModeEngine::instance().seedBuiltIns(room_uid);
        ESP_LOGI(TAG, "created room 0x%04X '%s'", room_uid, name);
    } else if (!RoomDirectory::instance().contains(room_uid)) {
        /* Identity remembers the room but the directory does not - restore it
         * rather than allocating a new one and losing every membership. */
        RoomDirectory::instance().createWithUid(room_uid, name);
        ModeEngine::instance().seedBuiltIns(room_uid);
    }

    RoomControllerAgent::instance().begin(room_uid);

    /* Relaying: this panel carries traffic from the main controller to the
     * devices it owns, and passes their replies back. */
    Protocol& proto = Protocol::instance();
    proto.setStateHandler(onPeerState);
    proto.setPeerLookup([](uint16_t uid, PeerRoute& out) {
        return DeviceDirectory::instance().route(uid, out);
    });
    proto.setPeerSeenCallback([](uint16_t uid, Transport via, const uint8_t* mac) {
        DeviceDirectory::instance().peerSeen(uid, via, mac);
    });
    proto.setForeignMessageHandler([](const MessagePacket& m, Transport v, const uint8_t* a) {
        return RoomControllerAgent::instance().onForeignMessage(m, v, a);
    });
    proto.setForeignAckHandler([](const AckPacket& a, Transport v, const uint8_t* l) {
        return RoomControllerAgent::instance().onForeignAck(a, v, l);
    });
    proto.setHeartbeatHandler([](const HeartbeatPacket& pkt, Transport via) {
        HeartbeatMonitor::instance().onHeartbeat(pkt, via);
    });
    HeartbeatMonitor::instance().begin();
    HeartbeatMonitor::instance().setObserver(
            [](uint16_t uid, DeviceType type, const uint8_t* st, uint8_t len) {
                onPeerState(uid, type, 0, st, len);
            });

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
        if (loop % OLED_FAST_EVERY == 0) {
            updateOLED_Light();
            updateOLED_Audio();
        }
        if (loop % OLED_SLOW_EVERY == 0) {
            updateOLED_Sensor();
        }

        /* Update GC9A01 main UI */
        if (loop % GC_UI_EVERY == 0) {
            drawGC_RoomUI();
        }

        /* E-Paper refresh every 5 min */
        if (esp_timer_get_time() - last_epaper_us > EPAPER_INTERVAL_US) {
            updateEPaper();
        }

        /* Ecosystem ticks */
        DeviceRuntime::instance().tick();
        RoomControllerAgent::instance().update();
        DeviceDirectory::instance().sweepStale();
        AutomationEngine::instance().evaluateRules();
        AutomationEngine::instance().runDueTasks();
        AutomationEngine::instance().expireOverrides();

        loop++;
        vTaskDelay(pdMS_TO_TICKS(MAIN_LOOP_PERIOD_MS));
    }
}
