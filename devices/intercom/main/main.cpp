/*
 * =============================================================================
 * FILE:        main.cpp
 * PROJECT:     Doorbell / Intercom — outdoor unit
 * AUTHOR:      AbedX69
 * VERSION:     2.0.0
 * PLATFORM:    XIAO ESP32-S3 Sense
 * =============================================================================
 *
 * The unit by the front door: camera, button, microphone, speaker, and a relay
 * for the door strike.
 *
 * !! NOT COMPILE-VERIFIED !!
 * No ESP-IDF toolchain in the development environment and no hardware to point
 * at anything. The parts with rules rather than registers — button debounce and
 * cooldown, motion thresholds — were pushed into components/system/doorbell and
 * components/system/motion_detector, which have 24 host tests between them.
 * What is left here is wiring, and wiring is what the first flash will test.
 *
 * HOW IT BEHAVES
 * --------------
 *   Idle       Camera in grayscale, checking for motion every ~200 ms. Cheap.
 *   Ring       Button pressed: RING over the protocol, chime, camera switches
 *              to JPEG, stream comes up, mic goes live.
 *   Answered   Controller sends ANSWER: talk path opens.
 *   Released   Controller sends RELEASE_DOOR: strike energised for a fixed
 *              time, then dropped no matter what.
 *   Timeout    Nobody answers within RING_TIMEOUT_S: back to idle, stream down.
 *
 * WHY THE CAMERA CHANGES FORMAT
 * -----------------------------
 * Motion detection wants luminance; streaming wants JPEG. Decoding JPEG every
 * frame just to look for motion would cost more than the feature is worth, so
 * the sensor runs in GRAYSCALE while idle and is reinitialised into JPEG when
 * a call starts. Reinit takes a moment, which is why it happens on the ring
 * rather than per frame.
 *
 * PIN MAP (XIAO ESP32-S3 Sense)
 * -----------------------------
 *   Camera        on-board ribbon (see components/hardware/camera)
 *   Button        D0 / GPIO1, active low, internal pull-up
 *   Strike relay  D1 / GPIO2, active-low module (see the Relay below)
 *   Status LED    D2 / GPIO3
 *   Mic INMP441   WS=D3/GPIO4  SCK=D4/GPIO5  SD=D5/GPIO6
 *   Spk MAX98357  BCLK=D6/GPIO43 LRC=D7/GPIO44 DIN=D8/GPIO7
 * =============================================================================
 */

#include <cstdio>
#include <cstring>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

/* Hardware */
#include "camera.h"
#include "intercom_audio.h"
#include "relay.h"

/* Ecosystem */
#include "config_store.h"
#include "device_directory.h"
#include "device_runtime.h"
#include "doorbell.h"
#include "motion_detector.h"
#include "protocol.h"
#include "protocol_packet.h"
#include "video_streamer.h"

static const char* TAG = "Doorbell";

/* ═══════════════════════════════════════════════════════════════════════
 * CONSTANTS
 * ═══════════════════════════════════════════════════════════════════════ */

static constexpr uint16_t FW_VERSION = 0x0200;
static constexpr uint8_t HW_REVISION = 1;

static constexpr uint32_t LOOP_PERIOD_MS = 20; /**< Button poll interval. */
static constexpr uint32_t MOTION_EVERY   = 10; /**< Motion check every N loops (~200 ms). */
static constexpr uint32_t RING_TIMEOUT_S = 60; /**< Unanswered call gives up. */

/**
 * Longest the strike may ever be energised, whatever the controller asks for.
 *
 * A door strike is a coil. Held on it overheats, and a compromised or confused
 * controller asking for "open for an hour" must not be able to cook it — or
 * leave the front door unlatched. The device enforces its own ceiling rather
 * than trusting the number it was sent.
 */
static constexpr uint16_t DOOR_RELEASE_MAX_MS     = 10000;
static constexpr uint16_t DOOR_RELEASE_DEFAULT_MS = 3000;

/* Motion detection grid, matching the detector's expectations. */
static constexpr int GRAY_W = 160;
static constexpr int GRAY_H = 120;

/* ═══════════════════════════════════════════════════════════════════════
 * PINS
 * ═══════════════════════════════════════════════════════════════════════ */

#define PIN_BUTTON GPIO_NUM_1
#define PIN_STRIKE GPIO_NUM_2
#define PIN_LED    GPIO_NUM_3

#define PIN_MIC_WS  4
#define PIN_MIC_SCK 5
#define PIN_MIC_SD  6

#define PIN_SPK_BCLK 43
#define PIN_SPK_LRC  44
#define PIN_SPK_DIN  7

/* ═══════════════════════════════════════════════════════════════════════
 * OBJECTS + STATE
 * ═══════════════════════════════════════════════════════════════════════ */

static Camera camera;
static VideoStreamer streamer(camera);
static Doorbell button;
static MotionDetector motion;
static IntercomAudio audio;
/*
 * Polarity is stated rather than defaulted. Relay's constructor defaults to
 * active_low, which is right for most breakout boards — but "most" is not a
 * basis for deciding which way a door lock fails. Getting this backwards
 * means the strike is energised whenever the board is powered.
 */
static Relay strike(PIN_STRIKE, /* active_low = */ true);

/** What the unit is doing. */
enum class CallState : uint8_t {
    IDLE = 0,
    RINGING,   ///< Announced; waiting for someone to answer.
    ANSWERED,  ///< Talk path open.
};

static CallState call_state    = CallState::IDLE;
static int64_t ring_started_us = 0;
static int64_t strike_until_us = 0;
static bool chime_enabled      = true;
static bool motion_state       = false;
static uint8_t gray_frame[GRAY_W * GRAY_H];

/* ═══════════════════════════════════════════════════════════════════════
 * HELPERS
 * ═══════════════════════════════════════════════════════════════════════ */

static void setLed(bool on) {
    gpio_set_level(PIN_LED, on ? 1 : 0);
}

/**
 * @brief Switch the sensor between motion mode and streaming mode.
 *
 * Reinitialising the camera is not free, so this is called on state changes
 * only — never inside the loop.
 */
static void useStreamingCamera(bool streaming) {
    camera.deinit();
    const esp_err_t err =
            streaming ? camera.init(FRAMESIZE_VGA, 12) : camera.init(FRAMESIZE_QVGA, 12);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "camera reinit failed: %s", esp_err_to_name(err));
        return;
    }
    motion.reset(); /* exposure will settle again; do not report that as motion */
}

/** @brief Energise the strike for a bounded time. */
static void releaseDoor(uint16_t requested_ms) {
    uint16_t ms = requested_ms == 0 ? DOOR_RELEASE_DEFAULT_MS : requested_ms;
    if (ms > DOOR_RELEASE_MAX_MS) {
        ESP_LOGW(TAG, "release of %u ms clamped to %u", ms, DOOR_RELEASE_MAX_MS);
        ms = DOOR_RELEASE_MAX_MS;
    }
    strike.on();
    strike_until_us = esp_timer_get_time() + static_cast<int64_t>(ms) * 1000;
    ESP_LOGW(TAG, "door released for %u ms", ms);
}

/** @brief Drop the strike the moment its time is up. */
static void serviceStrike(int64_t now_us) {
    if (strike_until_us != 0 && now_us >= strike_until_us) {
        strike.off();
        strike_until_us = 0;
        ESP_LOGI(TAG, "door strike released");
    }
}

static void endCall() {
    if (call_state == CallState::IDLE) {
        return;
    }
    call_state = CallState::IDLE;
    audio.setDirection(AudioDirection::IDLE);
    useStreamingCamera(false);
    button.reset();
    setLed(false);
    ESP_LOGI(TAG, "call ended");
    DeviceRuntime::instance().notifyStateChanged();
}

static void startCall(uint8_t press_count) {
    call_state      = CallState::RINGING;
    ring_started_us = esp_timer_get_time();
    setLed(true);

    useStreamingCamera(true);
    audio.setDirection(AudioDirection::LISTEN);

    uint8_t params[1] = {press_count};
    Protocol::instance().send(DeviceIdentity::instance().mainUid(), DeviceType::DOORBELL,
                              static_cast<uint8_t>(FnDoorbell::REPORT_RING), params, 1);

    ESP_LOGI(TAG, "ring (press %u)", press_count);
    DeviceRuntime::instance().notifyStateChanged();
}

/* ═══════════════════════════════════════════════════════════════════════
 * PROTOCOL
 * ═══════════════════════════════════════════════════════════════════════ */

static AckStatus onDoorbellCommand(uint16_t src_uid, uint8_t function_code, const uint8_t* params,
                                   uint8_t len) {
    switch (static_cast<FnDoorbell>(function_code)) {
        case FnDoorbell::STREAM_ON:
            if (call_state == CallState::IDLE) {
                useStreamingCamera(true);
            }
            return streamer.start() == ESP_OK ? AckStatus::OK : AckStatus::FAIL;

        case FnDoorbell::STREAM_OFF:
            streamer.stop();
            if (call_state == CallState::IDLE) {
                useStreamingCamera(false);
            }
            return AckStatus::OK;

        case FnDoorbell::SNAPSHOT:
            /* The image goes over HTTP, not the 22-byte protocol frame. The
             * ACK just says the camera is alive enough to serve one. */
            return camera.isReady() ? AckStatus::OK : AckStatus::FAIL;

        case FnDoorbell::ANSWER:
            if (call_state != CallState::RINGING) {
                return AckStatus::FAIL;
            }
            call_state = CallState::ANSWERED;
            audio.setDirection(AudioDirection::TALK);
            ESP_LOGI(TAG, "answered by 0x%04X", src_uid);
            DeviceRuntime::instance().notifyStateChanged();
            return AckStatus::OK;

        case FnDoorbell::HANG_UP:
            endCall();
            return AckStatus::OK;

        case FnDoorbell::RELEASE_DOOR: {
            /*
             * Only a controller may open the front door. uidIsController is
             * the whole check — without it any paired device on the network
             * could unlatch the house.
             */
            if (!uidIsController(src_uid)) {
                ESP_LOGW(TAG, "door release refused: 0x%04X is not a controller", src_uid);
                return AckStatus::UNAUTHORISED;
            }
            const uint16_t ms = len >= 2 ? protoGetU16(params) : DOOR_RELEASE_DEFAULT_MS;
            releaseDoor(ms);
            DeviceRuntime::instance().notifyStateChanged();
            return AckStatus::OK;
        }

        case FnDoorbell::SET_CHIME:
            if (len < 1) {
                return AckStatus::BAD_PARAMS;
            }
            chime_enabled = params[0] != 0;
            ConfigStore::instance().setBool("chime", chime_enabled);
            return AckStatus::OK;

        case FnDoorbell::REPORT_RING:
        case FnDoorbell::REPORT_MOTION:
            /* Outbound only; a controller sending these back is nonsense. */
            return AckStatus::NOT_SUPPORTED;
    }
    return AckStatus::UNKNOWN_FN;
}

/** STATE_RESPONSE for a DOORBELL: see FnDoorbell in protocol_types.h. */
static uint8_t doorbellStatus(uint8_t* out, uint8_t max) {
    if (max < 6) {
        return 0;
    }
    out[0] = call_state == CallState::RINGING ? 1 : 0;
    out[1] = streamer.isStreaming() ? 1 : 0;
    out[2] = motion_state ? 1 : 0;
    out[3] = strike_until_us != 0 ? 1 : 0;
    out[4] = chime_enabled ? 1 : 0;
    out[5] = call_state == CallState::ANSWERED ? 1 : 0;
    return 6;
}

/** @brief Blink the LED so an installer can tell which unit is which. */
static void identify() {
    for (int i = 0; i < 6; i++) {
        setLed(i % 2 == 0);
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    setLed(call_state != CallState::IDLE);
}

/**
 * @brief Drop the strike before a reboot.
 *
 * Without this, rebooting while the door is released leaves the coil
 * energised across the reset — the one failure mode that leaves a house open.
 */
static void onShutdown() {
    strike.off();
    strike_until_us = 0;
}

/* ═══════════════════════════════════════════════════════════════════════
 * LOOP HELPERS
 * ═══════════════════════════════════════════════════════════════════════ */

static void serviceButton(int64_t now_us) {
    const DoorbellEvent event = button.update(gpio_get_level(PIN_BUTTON), now_us);

    switch (event) {
        case DoorbellEvent::RING:
            if (call_state == CallState::IDLE) {
                startCall(button.pressCount());
            }
            break;

        case DoorbellEvent::REPEAT_PRESS:
            /* Counted by the component; the house is not disturbed again. */
            ESP_LOGI(TAG, "repeat press (%u this session)", button.pressCount());
            break;

        default:
            break;
    }
}

static void serviceMotion(int64_t now_us) {
    /* Streaming means the sensor is in JPEG, which captureGray cannot use —
     * and a live call is not a moment to be reporting motion anyway. */
    if (call_state != CallState::IDLE || streamer.isStreaming()) {
        return;
    }

    if (camera.captureGray(gray_frame, GRAY_W, GRAY_H) != ESP_OK) {
        return;
    }

    const MotionResult result = motion.feed(gray_frame, GRAY_W, GRAY_H, now_us);
    if (!result.motion) {
        return;
    }

    motion_state      = true;
    uint8_t params[1] = {1};
    Protocol::instance().send(DeviceIdentity::instance().mainUid(), DeviceType::DOORBELL,
                              static_cast<uint8_t>(FnDoorbell::REPORT_MOTION), params, 1);
    ESP_LOGI(TAG, "motion (%u%% of frame changed)", result.percent);
    DeviceRuntime::instance().notifyStateChanged();
}

static void serviceCallTimeout(int64_t now_us) {
    if (call_state != CallState::RINGING) {
        return;
    }
    if (now_us - ring_started_us > static_cast<int64_t>(RING_TIMEOUT_S) * 1000000) {
        ESP_LOGI(TAG, "nobody answered");
        endCall();
    }
}

/* ═══════════════════════════════════════════════════════════════════════
 * INIT
 * ═══════════════════════════════════════════════════════════════════════ */

static void initGpio() {
    gpio_config_t btn = {};
    btn.pin_bit_mask  = 1ULL << PIN_BUTTON;
    btn.mode          = GPIO_MODE_INPUT;
    btn.pull_up_en    = GPIO_PULLUP_ENABLE;
    gpio_config(&btn);

    gpio_config_t led = {};
    led.pin_bit_mask  = 1ULL << PIN_LED;
    led.mode          = GPIO_MODE_OUTPUT;
    gpio_config(&led);
    setLed(false);
}

extern "C" void app_main() {
    ESP_LOGI(TAG, "Doorbell / intercom outdoor unit v2");

    initGpio();
    strike.init();
    strike.off(); /* never come up with the door unlatched */

    DeviceRuntimeConfig cfg;
    cfg.type        = DeviceType::DOORBELL;
    cfg.fw_version  = FW_VERSION;
    cfg.hw_revision = HW_REVISION;
    cfg.on_command  = onDoorbellCommand;
    cfg.status      = doorbellStatus;
    cfg.on_identify = identify;
    cfg.on_shutdown = onShutdown;

    if (DeviceRuntime::instance().begin(cfg) != ESP_OK) {
        ESP_LOGE(TAG, "runtime failed to start");
    }

    chime_enabled = ConfigStore::instance().getBool("chime", true);

    if (camera.init(FRAMESIZE_QVGA, 12) != ESP_OK) {
        ESP_LOGE(TAG, "no camera — button and audio still work");
    }

    if (audio.init(PIN_MIC_WS, PIN_MIC_SCK, PIN_MIC_SD, PIN_SPK_BCLK, PIN_SPK_LRC, PIN_SPK_DIN) !=
        ESP_OK) {
        ESP_LOGE(TAG, "no audio — video and the button still work");
    }

    /*
     * The stream token is per-install and lives in NVS. There is no default:
     * a doorbell camera that streams to anyone who finds the port is worse
     * than one that does not stream at all, so an unconfigured unit refuses.
     */
    char token[65];
    ConfigStore::instance().getString("stream_tok", token, sizeof(token), "");
    if (token[0] == '\0') {
        ESP_LOGW(TAG, "no stream token set — streaming stays off until one is");
    } else {
        streamer.setAccessToken(token);
    }

    ESP_LOGI(TAG, "ready, uid 0x%04X", DeviceIdentity::instance().uid());

    uint32_t loop = 0;
    while (true) {
        const int64_t now_us = esp_timer_get_time();

        DeviceRuntime::instance().tick();
        serviceButton(now_us);
        serviceStrike(now_us);
        serviceCallTimeout(now_us);

        if (loop % MOTION_EVERY == 0) {
            serviceMotion(now_us);
        }

        loop++;
        vTaskDelay(pdMS_TO_TICKS(LOOP_PERIOD_MS));
    }
}
