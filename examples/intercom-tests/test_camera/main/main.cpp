/**
 * @file main.cpp
 * @brief Doorbell Outdoor Unit - Camera + ESP-NOW Alerts.
 * @author AbedX69
 * @date 2026-02-23
 * 
 * Complete outdoor unit firmware for XIAO ESP32-S3 Sense:
 *   - Video streaming via WiFi
 *   - Instant doorbell alerts via ESP-NOW
 *   - Button debouncing with cooldown
 * 
 * Hardware required:
 *   - XIAO ESP32-S3 Sense with camera module
 *   - Push button on GPIO1 (D0) - active LOW
 *   - WiFi network for video streaming
 * 
 * Endpoints:
 *   - http://<ip>/stream  - MJPEG video stream
 *   - http://<ip>/capture - Single JPEG snapshot
 *   - http://<ip>/status  - JSON status
 */

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

#include "camera.h"
#include "video_streamer.h"
#include "doorbell.h"
#include "motion_detector.h"

/* ─── Configuration ─────────────────────────────────────────────────────── */

#define WIFI_SSID     "YOUR_WIFI_SSID"      // Change this!
#define WIFI_PASS     "YOUR_WIFI_PASSWORD"  // Change this!

/* Doorbell button pin - XIAO D0 */
#define DOORBELL_BTN_PIN    GPIO_NUM_1

/* ESP-NOW channel - must match inside unit! */
#define ESPNOW_CHANNEL      1

static const char* TAG = "DoorbellOutdoor";

/* ─── Global instances ──────────────────────────────────────────────────── */

static Camera camera;
static VideoStreamer* streamer = nullptr;
static Doorbell doorbell;
static MotionDetector motion;

/* ─── Motion Detection Callback ─────────────────────────────────────────── */

/**
 * @brief Called when motion is detected.
 */
static void onMotionDetected(const MotionResult& result, void* ctx) {
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "╔═══════════════════════════════════════════╗");
    ESP_LOGI(TAG, "║  🚨 MOTION DETECTED!                      ║");
    ESP_LOGI(TAG, "║  Changed: %.1f%% (%d/%d cells)           ║",
             result.change_percent, result.changed_cells, result.total_cells);
    ESP_LOGI(TAG, "╚═══════════════════════════════════════════╝");
    ESP_LOGI(TAG, "");
    
    /* Send ESP-NOW alert for motion (same as doorbell but different type) */
    /* You could add a separate message type for motion alerts */
}

/* ─── Doorbell Callbacks ────────────────────────────────────────────────── */

/**
 * @brief Called when doorbell button is pressed.
 */
static void onDoorbellRing(uint16_t ring_count, void* ctx) {
    ESP_LOGI(TAG, "╔═══════════════════════════════════════════╗");
    ESP_LOGI(TAG, "║  🔔 DOORBELL PRESSED! Ring #%d            ║", ring_count);
    ESP_LOGI(TAG, "╚═══════════════════════════════════════════╝");
    
    /* Here you could:
     * - Flash an LED
     * - Play a local beep (if speaker connected)
     * - Trigger a capture for local storage
     */
}

/**
 * @brief Called when ESP-NOW send completes.
 */
static void onDoorbellSent(bool success, void* ctx) {
    if (success) {
        ESP_LOGI(TAG, "✓ Alert sent successfully");
    } else {
        ESP_LOGW(TAG, "✗ Alert send failed (no ACK)");
    }
}

/* ─── WiFi Event Handler ────────────────────────────────────────────────── */

static void wifi_event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "WiFi disconnected, reconnecting...");
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*)event_data;
        ESP_LOGI(TAG, "═══════════════════════════════════════════");
        ESP_LOGI(TAG, "  Got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "  Stream URL: http://" IPSTR "/stream", IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "═══════════════════════════════════════════");
        
        /* Start video streamer once we have IP */
        if (streamer && !streamer->isRunning()) {
            VideoStreamerConfig config;
            config.max_fps = 15;
            streamer->begin(config);
        }
    }
}

/* ─── WiFi Initialization ───────────────────────────────────────────────── */

static esp_err_t wifi_init(void) {
    ESP_LOGI(TAG, "Initializing WiFi...");
    
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, nullptr, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, nullptr, nullptr));
    
    wifi_config_t wifi_config = {};
    strncpy((char*)wifi_config.sta.ssid, WIFI_SSID, sizeof(wifi_config.sta.ssid));
    strncpy((char*)wifi_config.sta.password, WIFI_PASS, sizeof(wifi_config.sta.password));
    
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    
    ESP_LOGI(TAG, "WiFi initialized, connecting to %s...", WIFI_SSID);
    return ESP_OK;
}

/* ─── Frame Callback (for motion detection) ─────────────────────────────── */

/**
 * @brief Called for every captured frame.
 * 
 * This is where we feed frames to the motion detector.
 * Note: For JPEG frames, motion detection is approximate.
 * For best results, you could temporarily switch to RGB565.
 */
static void on_frame_captured(const uint8_t* buf, size_t len, void* ctx) {
    /* The video streamer gives us raw buffer data, but motion detector
     * needs camera_fb_t. We'll process directly in the main loop instead.
     * This callback is kept for frame counting/logging. */
    
    static uint32_t frame_count = 0;
    frame_count++;
    
    /* Log every 100 frames */
    if (frame_count % 100 == 0) {
        ESP_LOGD(TAG, "Frame %lu captured, size: %d bytes", 
                 (unsigned long)frame_count, (int)len);
    }
}

/* ─── Test Camera Settings ──────────────────────────────────────────────── */

static void test_camera_settings(void) {
    ESP_LOGI(TAG, "Testing camera settings...");
    
    /* Test resolution changes */
    ESP_LOGI(TAG, "Setting QVGA (320x240)...");
    camera.setFrameSize(FRAMESIZE_QVGA);
    vTaskDelay(pdMS_TO_TICKS(1000));
    
    ESP_LOGI(TAG, "Setting VGA (640x480)...");
    camera.setFrameSize(FRAMESIZE_VGA);
    vTaskDelay(pdMS_TO_TICKS(1000));
    
    ESP_LOGI(TAG, "Setting SVGA (800x600)...");
    camera.setFrameSize(FRAMESIZE_SVGA);
    vTaskDelay(pdMS_TO_TICKS(1000));
    
    /* Back to VGA for streaming */
    ESP_LOGI(TAG, "Returning to VGA for streaming");
    camera.setFrameSize(FRAMESIZE_VGA);
    
    /* Test image adjustments */
    ESP_LOGI(TAG, "Testing brightness +2...");
    camera.setBrightness(2);
    vTaskDelay(pdMS_TO_TICKS(500));
    
    ESP_LOGI(TAG, "Resetting brightness to 0");
    camera.setBrightness(0);
    
    ESP_LOGI(TAG, "Camera settings test complete");
}

/* ─── Main Application ──────────────────────────────────────────────────── */

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "═══════════════════════════════════════════");
    ESP_LOGI(TAG, "  INTERCOM OUTDOOR UNIT");
    ESP_LOGI(TAG, "  XIAO ESP32-S3 Sense");
    ESP_LOGI(TAG, "═══════════════════════════════════════════");
    
    /* Note: NVS will be initialized by doorbell component */
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 1: Initialize Doorbell (ESP-NOW + Button)
     * ─────────────────────────────────────────────────────────────────────
     * This must come BEFORE WiFi connection because ESP-NOW needs to set
     * the channel first. Once WiFi connects, it will use the router's
     * channel, and ESP-NOW will adapt.
     * ───────────────────────────────────────────────────────────────────── */
    
    ESP_LOGI(TAG, "Initializing doorbell...");
    
    DoorbellConfig bell_config;
    bell_config.button_pin   = DOORBELL_BTN_PIN;
    bell_config.wifi_channel = ESPNOW_CHANNEL;
    bell_config.cooldown_ms  = 3000;  // 3 second cooldown between rings
    bell_config.active_low   = true;  // Button pulls to GND
    
    if (!doorbell.init(bell_config)) {
        ESP_LOGE(TAG, "Doorbell initialization failed!");
        /* Continue anyway - camera/streaming still useful */
    } else {
        doorbell.setRingCallback(onDoorbellRing, nullptr);
        doorbell.setSendCallback(onDoorbellSent, nullptr);
    }
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 2: Initialize Camera
     * ───────────────────────────────────────────────────────────────────── */
    
    ESP_LOGI(TAG, "Initializing camera...");
    
    CameraConfig cam_config;
    cam_config.frame_size   = FRAMESIZE_VGA;      // 640x480
    cam_config.pixel_format = PIXFORMAT_JPEG;
    cam_config.jpeg_quality = 12;                 // Good quality
    cam_config.fb_count     = 2;                  // Double buffering
    
    if (!camera.init(cam_config)) {
        ESP_LOGE(TAG, "Camera initialization failed!");
        ESP_LOGE(TAG, "Check that the camera module is properly connected.");
        /* Continue anyway for doorbell functionality */
    } else {
        ESP_LOGI(TAG, "Camera initialized: %dx%d", 
                 camera.getWidth(), camera.getHeight());
    }
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 3: Initialize Motion Detector
     * ───────────────────────────────────────────────────────────────────── */
    
    ESP_LOGI(TAG, "Initializing motion detector...");
    
    MotionConfig motion_config;
    motion_config.cell_threshold   = 25;    // Sensitivity per cell
    motion_config.motion_threshold = 10;    // 10% of cells must change
    motion_config.cooldown_ms      = 5000;  // 5 second cooldown
    motion_config.enabled          = true;
    
    if (!motion.init(motion_config)) {
        ESP_LOGE(TAG, "Motion detector initialization failed!");
    } else {
        motion.setCallback(onMotionDetected, nullptr);
        
        /* Optional: Add detection zones (ignore certain areas) */
        /* Example: Only monitor bottom 2/3 of frame (ignore sky) */
        // MotionZone zone;
        // zone.x1 = 0;
        // zone.y1 = 5;  // Start from row 5 (skip top 1/3)
        // zone.x2 = MOTION_GRID_WIDTH - 1;
        // zone.y2 = MOTION_GRID_HEIGHT - 1;
        // zone.enabled = true;
        // motion.addZone(zone);
    }
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 4: Create video streamer (starts when WiFi connects)
     * ───────────────────────────────────────────────────────────────────── */
    
    if (camera.isInitialized()) {
        streamer = new VideoStreamer(camera);
        streamer->setFrameCallback(on_frame_captured, nullptr);
    }
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 5: Connect to WiFi
     * ─────────────────────────────────────────────────────────────────────
     * Note: When WiFi connects, it may change the channel. ESP-NOW will
     * still work but the inside unit needs to be on the same channel.
     * For production, you'd want channel synchronization.
     * ───────────────────────────────────────────────────────────────────── */
    
    wifi_init();
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 6: Main loop - motion detection + stats
     * ───────────────────────────────────────────────────────────────────── */
    
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "Ready! Press the doorbell button to test.");
    ESP_LOGI(TAG, "Motion detection is active.");
    ESP_LOGI(TAG, "Stream will be available once WiFi connects.");
    ESP_LOGI(TAG, "");
    
    /* Motion detection loop */
    while (true) {
        /* Process frames for motion detection */
        if (camera.isInitialized() && motion.isEnabled()) {
            camera_fb_t* fb = camera.capture();
            if (fb) {
                motion.processFrame(fb);
                camera.returnFrameBuffer(fb);
            }
        }
        
        /* Small delay to control motion detection rate */
        vTaskDelay(pdMS_TO_TICKS(200));  // ~5 fps for motion detection
        
        /* Print stats every 10 seconds */
        static uint32_t last_stats = 0;
        uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;
        
        if (now - last_stats >= 10000) {
            last_stats = now;
            
            ESP_LOGI(TAG, "─── Status ─────────────────────────────────");
            ESP_LOGI(TAG, "Doorbell rings: %d", doorbell.getRingCount());
            ESP_LOGI(TAG, "Motion events: %lu", (unsigned long)motion.getMotionCount());
            
            if (motion.getTimeSinceLastMotion() < UINT32_MAX) {
                ESP_LOGI(TAG, "Last motion: %lu ms ago", 
                         (unsigned long)motion.getTimeSinceLastMotion());
            }
            
            if (streamer && streamer->isRunning()) {
                StreamStats stats;
                streamer->getStats(stats);
                
                ESP_LOGI(TAG, "Stream: %.1f FPS, %d clients, %lu KB sent",
                         stats.current_fps,
                         stats.active_clients,
                         (unsigned long)(stats.bytes_sent / 1024));
            }
            ESP_LOGI(TAG, "────────────────────────────────────────────");
        }
    }
}
