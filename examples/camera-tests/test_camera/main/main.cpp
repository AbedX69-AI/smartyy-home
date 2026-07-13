/**
 * @file main.cpp
 * @brief Test application for Camera and VideoStreamer components.
 * @author AbedX69
 * @date 2026-02-23
 * 
 * Tests the camera initialization and MJPEG streaming on XIAO ESP32-S3 Sense.
 * 
 * Hardware required:
 *   - XIAO ESP32-S3 Sense with camera module attached
 *   - WiFi network for streaming
 * 
 * Test sequence:
 *   1. Initialize camera
 *   2. Connect to WiFi
 *   3. Start video streamer
 *   4. Stream available at http://<ip>/stream
 *   5. Capture available at http://<ip>/capture
 */

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

#include "camera.h"
#include "video_streamer.h"

/* ─── Configuration ─────────────────────────────────────────────────────── */

#define WIFI_SSID     "YOUR_WIFI_SSID"      // Change this!
#define WIFI_PASS     "YOUR_WIFI_PASSWORD"  // Change this!

static const char* TAG = "CameraTest";

/* ─── Global instances ──────────────────────────────────────────────────── */

static Camera camera;
static VideoStreamer* streamer = nullptr;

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

/* ─── Frame Callback (for motion detection, etc.) ───────────────────────── */

static void on_frame_captured(const uint8_t* buf, size_t len, void* ctx) {
    /* Called for every captured frame.
     * You could do motion detection here by comparing frames.
     * Keep this fast - it runs in the streaming task! */
    
    static uint32_t frame_count = 0;
    frame_count++;
    
    /* Log every 100 frames */
    if (frame_count % 100 == 0) {
        ESP_LOGI(TAG, "Frame %lu captured, size: %d bytes", 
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
    ESP_LOGI(TAG, "  XIAO ESP32-S3 Sense Camera Test");
    ESP_LOGI(TAG, "═══════════════════════════════════════════");
    
    /* Initialize NVS (required for WiFi) */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 1: Initialize Camera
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
        return;
    }
    
    ESP_LOGI(TAG, "Camera initialized: %dx%d", 
             camera.getWidth(), camera.getHeight());
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 2: Quick capture test
     * ───────────────────────────────────────────────────────────────────── */
    
    ESP_LOGI(TAG, "Testing capture...");
    
    camera_fb_t* fb = camera.capture();
    if (fb) {
        ESP_LOGI(TAG, "Capture successful: %dx%d, %d bytes",
                 fb->width, fb->height, (int)fb->len);
        camera.returnFrameBuffer(fb);
    } else {
        ESP_LOGE(TAG, "Capture failed!");
    }
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 3: Create video streamer (but don't start yet)
     * ───────────────────────────────────────────────────────────────────── */
    
    streamer = new VideoStreamer(camera);
    streamer->setFrameCallback(on_frame_captured, nullptr);
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 4: Connect to WiFi (streamer starts when IP is obtained)
     * ───────────────────────────────────────────────────────────────────── */
    
    wifi_init();
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 5: Test camera settings while waiting
     * ───────────────────────────────────────────────────────────────────── */
    
    vTaskDelay(pdMS_TO_TICKS(3000));  // Give WiFi time to connect
    // test_camera_settings();  // Uncomment to run settings tests
    
    /* ─────────────────────────────────────────────────────────────────────
     * Step 6: Main loop - print stats periodically
     * ───────────────────────────────────────────────────────────────────── */
    
    ESP_LOGI(TAG, "Entering main loop. Stream should be available soon.");
    
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(10000));  // Every 10 seconds
        
        if (streamer && streamer->isRunning()) {
            StreamStats stats;
            streamer->getStats(stats);
            
            ESP_LOGI(TAG, "Stream stats: %.1f FPS, %d clients, %lu frames, %lu KB sent",
                     stats.current_fps,
                     stats.active_clients,
                     (unsigned long)stats.frames_sent,
                     (unsigned long)(stats.bytes_sent / 1024));
        }
    }
}
