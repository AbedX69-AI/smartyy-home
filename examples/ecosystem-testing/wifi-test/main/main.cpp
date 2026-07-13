/*
 * =============================================================================
 * FILE:        main.cpp
 * PROJECT:     wifi-test
 * DESCRIPTION: Comprehensive test for the WiFi Manager component suite.
 * =============================================================================
 * 
 * MODES (set via build flags):
 * 
 *   -DWIFI_TEST_STA         → Connect to a router (set SSID/PASS build flags)
 *   -DWIFI_TEST_AP          → Start as access point
 *   -DWIFI_TEST_CAPTIVE     → Captive portal for WiFi setup (default)
 *   -DWIFI_TEST_NVS         → Load credentials from NVS (with AP fallback)
 * 
 * For STA mode, also set:
 *   -DWIFI_SSID=\"MyNetwork\"
 *   -DWIFI_PASS=\"MyPassword\"
 * 
 * =============================================================================
 */

#include <cstdio>
#include <cstring>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "wifi_manager.h"
#include "wifi_http_server.h"
#include "wifi_http_client.h"
#include "wifi_services.h"

static const char* TAG = "WiFiTest";

/* ─── Default Configuration ──────────────────────────────────────────────── */
#ifndef WIFI_SSID
#define WIFI_SSID       "YourSSID"
#endif

#ifndef WIFI_PASS
#define WIFI_PASS       "YourPassword"
#endif

#ifndef WIFI_AP_SSID
#define WIFI_AP_SSID    "ESP32-SmartHome"
#endif

#ifndef WIFI_AP_PASS
#define WIFI_AP_PASS    ""   // Empty = open network
#endif

#ifndef WIFI_HOSTNAME
#define WIFI_HOSTNAME   "esp32-device"
#endif

/* Default to captive portal mode */
#if !defined(WIFI_TEST_STA) && !defined(WIFI_TEST_AP) && \
    !defined(WIFI_TEST_CAPTIVE) && !defined(WIFI_TEST_NVS)
#define WIFI_TEST_CAPTIVE
#endif

/* =============================================================================
 * WiFi EVENT CALLBACK
 * ========================================================================== */

static void onWiFiEvent(WiFiEvent event, const WiFiEventInfo* info) {
    switch (event) {
        case WiFiEvent::STA_STARTED:
            ESP_LOGI(TAG, "📡 STA started");
            break;

        case WiFiEvent::CONNECTED:
            ESP_LOGI(TAG, "✅ Connected to AP");
            break;

        case WiFiEvent::GOT_IP:
            if (info) {
                ESP_LOGI(TAG, "🌐 Got IP: %s", info->ip_str);
            }
            break;

        case WiFiEvent::DISCONNECTED:
            ESP_LOGW(TAG, "❌ Disconnected from AP");
            break;

        case WiFiEvent::RECONNECTING:
            if (info) {
                ESP_LOGI(TAG, "🔄 Reconnecting... attempt %lu", (unsigned long)info->retry_num);
            }
            break;

        case WiFiEvent::RECONNECT_FAILED:
            ESP_LOGE(TAG, "💀 All reconnect attempts failed!");
            break;

        case WiFiEvent::AP_STARTED:
            ESP_LOGI(TAG, "📶 AP started");
            break;

        case WiFiEvent::AP_CLIENT_CONNECTED:
            if (info) {
                ESP_LOGI(TAG, "👤 Client connected: %02X:%02X:%02X:%02X:%02X:%02X",
                         info->client_mac[0], info->client_mac[1], info->client_mac[2],
                         info->client_mac[3], info->client_mac[4], info->client_mac[5]);
            }
            break;

        case WiFiEvent::AP_CLIENT_DISCONNECTED:
            ESP_LOGI(TAG, "👤 Client disconnected");
            break;

        case WiFiEvent::CHANNEL_CHANGED:
            if (info) {
                ESP_LOGI(TAG, "📻 Channel changed to %d (ESP-NOW should use this!)",
                         info->channel);
            }
            break;

        default:
            break;
    }
}

/* =============================================================================
 * CUSTOM HTTP ROUTES (for testing the HTTP server)
 * ========================================================================== */

/** GET /api/hello - simple test endpoint */
static esp_err_t handleHello(httpd_req_t* req) {
    return WiFiHttpServer::sendJSON(req, "{\"message\":\"Hello from ESP32!\"}");
}

/** GET /api/info - device info endpoint */
static esp_err_t handleInfo(httpd_req_t* req) {
    WiFiManager& wifi = WiFiManager::instance();

    char ip[16] = {};
    wifi.getIP(ip, sizeof(ip));
    uint8_t mac[6];
    wifi.getMAC(mac);

    char json[512];
    snprintf(json, sizeof(json),
             "{"
             "\"connected\":%s,"
             "\"ssid\":\"%s\","
             "\"ip\":\"%s\","
             "\"mac\":\"%02X:%02X:%02X:%02X:%02X:%02X\","
             "\"rssi\":%d,"
             "\"channel\":%d,"
             "\"heap\":%lu"
             "}",
             wifi.isConnected() ? "true" : "false",
             wifi.getSSID(), ip,
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
             wifi.getRSSI(), wifi.getChannel(),
             (unsigned long)esp_get_free_heap_size());

    return WiFiHttpServer::sendJSON(req, json);
}

/* =============================================================================
 * OTA PROGRESS CALLBACK
 * ========================================================================== */

static void onOTAProgress(size_t written, size_t total) {
    if (total > 0) {
        ESP_LOGI(TAG, "OTA: %d / %d (%d%%)",
                 (int)written, (int)total, (int)(written * 100 / total));
    }
}

/* =============================================================================
 * MAIN
 * ========================================================================== */

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "╔══════════════════════════════════════════╗");
#if defined(WIFI_TEST_STA)
    ESP_LOGI(TAG, "║    WiFi Test - STA MODE                  ║");
#elif defined(WIFI_TEST_AP)
    ESP_LOGI(TAG, "║    WiFi Test - AP MODE                   ║");
#elif defined(WIFI_TEST_NVS)
    ESP_LOGI(TAG, "║    WiFi Test - NVS MODE                  ║");
#else
    ESP_LOGI(TAG, "║    WiFi Test - CAPTIVE PORTAL MODE       ║");
#endif
    ESP_LOGI(TAG, "╚══════════════════════════════════════════╝");

    WiFiManager& wifi = WiFiManager::instance();
    WiFiHttpServer& server = WiFiHttpServer::instance();

    /* Register event callback */
    wifi.setEventCallback(onWiFiEvent);

    /* Channel change callback for ESP-NOW coordination */
    wifi.setChannelChangeCallback([](uint8_t ch) {
        ESP_LOGI(TAG, "📻 [ESP-NOW] Would update peers to channel %d", ch);
        /* In a real app:
         *   EspNowManager::instance().updatePeerChannel(ch);
         */
    });

    esp_err_t ret;

    /* ── Start WiFi based on mode ──────────────────────────────────── */
#if defined(WIFI_TEST_STA)
    ret = wifi.beginSTA(WIFI_SSID, WIFI_PASS);

#elif defined(WIFI_TEST_AP)
    const char* ap_pass = strlen(WIFI_AP_PASS) > 0 ? WIFI_AP_PASS : nullptr;
    ret = wifi.beginAP(WIFI_AP_SSID, ap_pass);

#elif defined(WIFI_TEST_NVS)
    ret = wifi.beginFromNVS(true, WIFI_AP_SSID);

#else  /* CAPTIVE PORTAL */
    ret = wifi.beginAP(WIFI_AP_SSID);
#endif

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "WiFi start failed: %s", esp_err_to_name(ret));
        while (true) vTaskDelay(pdMS_TO_TICKS(1000));
    }

    /* ── Wait a moment for WiFi to settle ──────────────────────────── */
    vTaskDelay(pdMS_TO_TICKS(1000));

    /* ── Start HTTP Server ─────────────────────────────────────────── */
#if defined(WIFI_TEST_CAPTIVE) || (!defined(WIFI_TEST_STA) && !defined(WIFI_TEST_AP) && !defined(WIFI_TEST_NVS))
    /* Captive portal mode: built-in WiFi setup page */
    server.beginCaptivePortal();
    ESP_LOGI(TAG, "Captive portal active - connect to '%s' and open browser", WIFI_AP_SSID);
#else
    /* Normal mode: custom routes */
    server.addRoute("/api/hello", HTTP_GET, handleHello);
    server.addRoute("/api/info", HTTP_GET, handleInfo);
    server.begin();
    ESP_LOGI(TAG, "HTTP server started with custom routes");
#endif

    /* ── Start mDNS ────────────────────────────────────────────────── */
    WiFiServices::startMDNS(WIFI_HOSTNAME, "ESP32 Smart Home Device");
    WiFiServices::addMDNSService("_http", "_tcp", 80);
    ESP_LOGI(TAG, "Device reachable at http://%s.local", WIFI_HOSTNAME);

    /* ── Register OTA endpoint ─────────────────────────────────────── */
    WiFiServices::setOTAProgressCallback(onOTAProgress);
    WiFiServices::registerOTAHandler(server.getHandle());
    ESP_LOGI(TAG, "OTA available at POST /api/ota");

    /* ── Validate firmware (if booted from OTA) ────────────────────── */
    WiFiServices::otaValidate();

    /* ── Status reporting loop ─────────────────────────────────────── */
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(30000));

        char ip[16] = {};
        wifi.getIP(ip, sizeof(ip));

        ESP_LOGI(TAG, "[Status] Connected=%s | SSID=%s | IP=%s | RSSI=%d | Ch=%d | Heap=%lu",
                 wifi.isConnected() ? "yes" : "no",
                 wifi.getSSID(), ip, wifi.getRSSI(), wifi.getChannel(),
                 (unsigned long)esp_get_free_heap_size());

#if defined(WIFI_TEST_STA)
        /* Test HTTP client (only when connected to internet) */
        if (wifi.isConnected()) {
            char resp[512] = {};
            int status = WiFiHttpClient::get("http://httpbin.org/ip", resp, sizeof(resp));
            if (status == 200) {
                ESP_LOGI(TAG, "HTTP GET test: %s", resp);
            } else {
                ESP_LOGW(TAG, "HTTP GET test failed: status=%d", status);
            }
        }
#endif
    }
}
