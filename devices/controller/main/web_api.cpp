/*
 * =============================================================================
 * FILE:        web_api.cpp
 * DESCRIPTION: REST API implementation for the web dashboard.
 * =============================================================================
 */

#include "web_api.h"
#include "dashboard.h"

#include <cstdio>
#include <cstring>
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"

static const char* TAG = "WebAPI";
static httpd_handle_t server = nullptr;

/* ── Constants ────────────────────────────────────────────────────────── */

static constexpr uint8_t  LEVEL_MAX          = 255; /**< Max light brightness. */
static constexpr uint8_t  AP_CHANNEL         = 1;   /**< AP channel (must match ESP-NOW). */
static constexpr uint8_t  AP_MAX_CONNECTIONS = 4;   /**< Max simultaneous AP clients. */
static constexpr uint16_t WEB_MAX_URI_HANDLERS = 10;  /**< URI handler slots. */
static constexpr size_t   WEB_HTTPD_STACK_SIZE   = 8192; /**< HTTP server task stack. */
static constexpr size_t   WPA2_MIN_PASS_LEN  = 8;   /**< Minimum WPA2 password length. */

/* ═══════════════════════════════════════════════════════════════════════════
 * HELPER: Simple JSON builder (no external dependency)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Send a JSON string response with CORS header.
 */
static esp_err_t send_json(httpd_req_t* req, const char* json) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_sendstr(req, json);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * GET / → Dashboard HTML
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief GET / — serve the embedded dashboard HTML.
 */
static esp_err_t handle_root(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_sendstr(req, DASHBOARD_HTML);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * GET /api/devices → JSON device list
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Map a DeviceRole to a human-readable string.
 */
static const char* roleStr(DeviceRole r) {
    switch (r) {
        case DeviceRole::CONTROLLER: return "Controller";
        case DeviceRole::LIGHT:      return "Light";
        case DeviceRole::SENSOR:     return "Sensor";
        case DeviceRole::SWITCH:     return "Switch";
        case DeviceRole::SOCKET:     return "Socket";
        case DeviceRole::GATEWAY:    return "Gateway";
        case DeviceRole::CAMERA:     return "Camera";
        case DeviceRole::AUDIO:      return "Audio";
        case DeviceRole::GARAGE:     return "Garage";
        default:                     return "Unknown";
    }
}

/**
 * @brief GET /api/devices — JSON list of registered devices.
 */
static esp_err_t handle_devices(httpd_req_t* req) {
    DeviceRegistry& reg = DeviceRegistry::instance();
    const DeviceEntry* devs[MAX_DEVICES];
    uint8_t count = reg.getDevices(devs, MAX_DEVICES);

    /* Build JSON manually (no cJSON dependency) */
    char buf[1024];
    int pos = 0;
    pos += snprintf(buf + pos, sizeof(buf) - pos, "{\"devices\":[");

    for (uint8_t i = 0; i < count; i++) {
        if (i > 0) pos += snprintf(buf + pos, sizeof(buf) - pos, ",");
        pos += snprintf(buf + pos, sizeof(buf) - pos,
            "{\"name\":\"%s\",\"role\":\"%s\",\"online\":%s,"
            "\"mac\":\"%02X:%02X:%02X:%02X:%02X:%02X\","
            "\"fw\":\"%d.%d\",\"heartbeats\":%lu}",
            devs[i]->name,
            roleStr(devs[i]->role),
            devs[i]->online ? "true" : "false",
            devs[i]->mac[0], devs[i]->mac[1], devs[i]->mac[2],
            devs[i]->mac[3], devs[i]->mac[4], devs[i]->mac[5],
            devs[i]->fw_version >> 8, devs[i]->fw_version & 0xFF,
            (unsigned long)devs[i]->heartbeat_count);
    }

    pos += snprintf(buf + pos, sizeof(buf) - pos, "]}");
    return send_json(req, buf);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * GET /api/light → light state
 * POST /api/light → send command
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief GET /api/light — cached light state.
 */
static esp_err_t handle_light_get(httpd_req_t* req) {
    const DeviceEntry* light = DeviceRegistry::instance().findByRole(DeviceRole::LIGHT);
    char buf[128];
    snprintf(buf, sizeof(buf),
        "{\"on\":%s,\"level\":%d,\"name\":\"%s\",\"online\":%s}",
        cached_light_on ? "true" : "false",
        cached_light_level,
        light ? light->name : "No light",
        (light && light->online) ? "true" : "false");
    return send_json(req, buf);
}

/**
 * @brief POST /api/light — forward on/off/toggle/level command to the light.
 */
static esp_err_t handle_light_post(httpd_req_t* req) {
    char body[128] = {};
    int received = httpd_req_recv(req, body, sizeof(body) - 1);
    if (received <= 0) return send_json(req, "{\"error\":\"no body\"}");

    const DeviceEntry* light = DeviceRegistry::instance().findByRole(DeviceRole::LIGHT);
    if (!light || !light->online) {
        return send_json(req, "{\"error\":\"no light online\"}");
    }

    MessageProtocol& msg = MessageProtocol::instance();

    /* Parse command (simple string search, no JSON parser needed) */
    if (strstr(body, "\"toggle\"")) {
        msg.sendCommand(light->mac, CmdId::TOGGLE);
    } else if (strstr(body, "\"on\"")) {
        msg.sendCommand(light->mac, CmdId::ON);
    } else if (strstr(body, "\"off\"")) {
        msg.sendCommand(light->mac, CmdId::OFF);
    } else if (strstr(body, "\"level\"")) {
        /* Extract value */
        char* vp = strstr(body, "\"value\"");
        if (vp) {
            int val = 0;
            sscanf(vp, "\"value\":%d", &val);
            uint8_t level = (uint8_t)(val > LEVEL_MAX ? LEVEL_MAX : (val < 0 ? 0 : val));
            msg.sendCommand(light->mac, CmdId::SET_LEVEL, &level, 1);
        }
    }

    return send_json(req, "{\"ok\":true}");
}

/* ═══════════════════════════════════════════════════════════════════════════
 * GET /api/sensor → latest readings
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief GET /api/sensor — cached temperature/humidity readings.
 */
static esp_err_t handle_sensor(httpd_req_t* req) {
    const DeviceEntry* sensor = DeviceRegistry::instance().findByRole(DeviceRole::SENSOR);
    char buf[128];
    snprintf(buf, sizeof(buf),
        "{\"temp\":%.1f,\"humidity\":%.1f,\"name\":\"%s\",\"online\":%s}",
        cached_temp, cached_humidity,
        sensor ? sensor->name : "No sensor",
        (sensor && sensor->online) ? "true" : "false");
    return send_json(req, buf);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * POST /api/garage → send garage command
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief POST /api/garage — forward open/close/stop command to the garage.
 */
static esp_err_t handle_garage_post(httpd_req_t* req) {
    char body[64] = {};
    httpd_req_recv(req, body, sizeof(body) - 1);

    const DeviceEntry* garage = DeviceRegistry::instance().findByRole(DeviceRole::GARAGE);
    if (!garage || !garage->online) {
        return send_json(req, "{\"error\":\"no garage online\"}");
    }

    MessageProtocol& msg = MessageProtocol::instance();

    if (strstr(body, "\"open\"")) {
        msg.sendCommand(garage->mac, CmdId::GARAGE_OPEN);
    } else if (strstr(body, "\"close\"")) {
        msg.sendCommand(garage->mac, CmdId::GARAGE_CLOSE);
    } else if (strstr(body, "\"stop\"")) {
        msg.sendCommand(garage->mac, CmdId::GARAGE_STOP);
    }

    return send_json(req, "{\"ok\":true}");
}

/* ═══════════════════════════════════════════════════════════════════════════
 * STARTUP
 * ═══════════════════════════════════════════════════════════════════════════ */

esp_err_t web_api_start(const char* ssid, const char* password) {
    /* ── WiFi AP mode ──────────────────────────────────────────────── */
    /*
     * Note: ESP-NOW was already initialized in STA mode.
     * We switch to APSTA mode so both work simultaneously.
     * ESP-NOW continues on channel 1, AP also on channel 1.
     */
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));

    wifi_config_t ap_cfg = {};
    strncpy((char*)ap_cfg.ap.ssid, ssid, sizeof(ap_cfg.ap.ssid));
    ap_cfg.ap.ssid_len = strlen(ssid);
    if (password && strlen(password) >= WPA2_MIN_PASS_LEN) {
        strncpy((char*)ap_cfg.ap.password, password, sizeof(ap_cfg.ap.password));
        ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    }
    ap_cfg.ap.channel = AP_CHANNEL;
    ap_cfg.ap.max_connection = AP_MAX_CONNECTIONS;

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));

    /* Create AP netif */
    esp_netif_create_default_wifi_ap();

    ESP_LOGI(TAG, "WiFi AP started: \"%s\" (192.168.4.1)", ssid);

    /* ── HTTP Server ───────────────────────────────────────────────── */
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = WEB_MAX_URI_HANDLERS;
    config.stack_size = WEB_HTTPD_STACK_SIZE;

    ESP_ERROR_CHECK(httpd_start(&server, &config));

    /* Register routes */
    httpd_uri_t uri_root = { .uri = "/", .method = HTTP_GET,
                              .handler = handle_root };
    httpd_uri_t uri_devices = { .uri = "/api/devices", .method = HTTP_GET,
                                 .handler = handle_devices };
    httpd_uri_t uri_light_get = { .uri = "/api/light", .method = HTTP_GET,
                                   .handler = handle_light_get };
    httpd_uri_t uri_light_post = { .uri = "/api/light", .method = HTTP_POST,
                                    .handler = handle_light_post };
    httpd_uri_t uri_sensor = { .uri = "/api/sensor", .method = HTTP_GET,
                                .handler = handle_sensor };
    httpd_uri_t uri_garage = { .uri = "/api/garage", .method = HTTP_POST,
                                .handler = handle_garage_post };

    httpd_register_uri_handler(server, &uri_root);
    httpd_register_uri_handler(server, &uri_devices);
    httpd_register_uri_handler(server, &uri_light_get);
    httpd_register_uri_handler(server, &uri_light_post);
    httpd_register_uri_handler(server, &uri_sensor);
    httpd_register_uri_handler(server, &uri_garage);

    ESP_LOGI(TAG, "HTTP server started on port 80");
    ESP_LOGI(TAG, "Dashboard: http://192.168.4.1");

    return ESP_OK;
}

void web_api_stop() {
    if (server) {
        httpd_stop(server);
        server = nullptr;
    }
}
