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

static const char* TAG       = "WebAPI";
static httpd_handle_t server = nullptr;

/* ── Constants ────────────────────────────────────────────────────────── */

static constexpr int BRIGHTNESS_MAX            = 100;  /**< v2 brightness is a percentage. */
static constexpr uint8_t AP_CHANNEL            = 1;    /**< AP channel (must match ESP-NOW). */
static constexpr uint8_t AP_MAX_CONNECTIONS    = 4;    /**< Max simultaneous AP clients. */
static constexpr uint16_t WEB_MAX_URI_HANDLERS = 10;   /**< URI handler slots. */
static constexpr size_t WEB_HTTPD_STACK_SIZE   = 8192; /**< HTTP server task stack. */
static constexpr size_t WPA2_MIN_PASS_LEN      = 8;    /**< Minimum WPA2 password length. */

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
 * SHARED PLUMBING
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief First online device of a given type.
 *
 * The REST API predates rooms and speaks in singulars - "the light", "the
 * garage". That stays true for the built-in dashboard; anything that needs to
 * address a specific device uses its UID via /api/devices.
 *
 * @return Its UID, or UID_BROADCAST if there is none online.
 */
static uint16_t firstOnlineOfType(DeviceType type) {
    uint16_t found = UID_BROADCAST;
    DeviceDirectory::instance().forEach([&](const DeviceEntry& d) {
        if (d.type == type && d.isOnline()) {
            found = d.uid;
            return false;
        }
        return true;
    });
    return found;
}

/** @brief Send one command to a device found by type. */
static bool sendToType(DeviceType type, uint8_t fn, const uint8_t* params = nullptr,
                       uint8_t len = 0) {
    const uint16_t uid = firstOnlineOfType(type);
    if (!uidIsAssignable(uid)) {
        return false;
    }
    return Protocol::instance().send(uid, type, fn, params, len) == ESP_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * GET /api/devices → JSON device list
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief GET /api/devices — JSON list of paired devices.
 *
 * Streamed in chunks rather than assembled in one buffer. The old version
 * wrote into a fixed 1 KB array with `snprintf(buf + pos, sizeof(buf) - pos,
 * ...)`; once pos passed 1024 that length argument underflowed (size_t) to a
 * huge value and snprintf would happily write past the end. With v1's 32-device
 * cap it stayed under the line by luck. v2 allows 256, so it would not have.
 */
static esp_err_t handle_devices(httpd_req_t* req) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    httpd_resp_sendstr_chunk(req, "{\"devices\":[");

    bool first = true;
    DeviceDirectory::instance().forEach([&](const DeviceEntry& dev) {
        char item[256];
        const int n = snprintf(item, sizeof(item),
                               "%s{\"uid\":%u,\"name\":\"%s\",\"type\":\"%s\",\"online\":%s,"
                               "\"room\":%u,\"fw\":\"%u.%u\",\"transport\":\"%s\"}",
                               first ? "" : ",", dev.uid, dev.name, deviceTypeName(dev.type),
                               dev.isOnline() ? "true" : "false", dev.room_uid,
                               static_cast<unsigned>(dev.fw_version >> 8),
                               static_cast<unsigned>(dev.fw_version & 0xFF),
                               transportName(dev.default_transport));
        first       = false;

        /* Truncated entries are dropped rather than sent malformed - a
         * half-written object breaks the whole JSON document. */
        if (n > 0 && static_cast<size_t>(n) < sizeof(item)) {
            httpd_resp_sendstr_chunk(req, item);
        }
        return true;
    });

    httpd_resp_sendstr_chunk(req, "]}");
    return httpd_resp_sendstr_chunk(req, nullptr); /* end of chunked response */
}

/* ═══════════════════════════════════════════════════════════════════════════
 * GET /api/light → light state
 * POST /api/light → send command
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief GET /api/light — cached light state.
 */
static esp_err_t handle_light_get(httpd_req_t* req) {
    const uint16_t uid       = firstOnlineOfType(DeviceType::LIGHT);
    const DeviceEntry* light = DeviceDirectory::instance().find(uid);
    char buf[160];
    snprintf(buf, sizeof(buf), "{\"on\":%s,\"level\":%u,\"name\":\"%s\",\"online\":%s}",
             cached_light_on ? "true" : "false", cached_light_level,
             light ? light->name : "No light", light ? "true" : "false");
    return send_json(req, buf);
}

/**
 * @brief POST /api/light — forward on/off/toggle/level command to the light.
 */
static esp_err_t handle_light_post(httpd_req_t* req) {
    char body[128] = {};
    int received   = httpd_req_recv(req, body, sizeof(body) - 1);
    if (received <= 0)
        return send_json(req, "{\"error\":\"no body\"}");

    if (!uidIsAssignable(firstOnlineOfType(DeviceType::LIGHT))) {
        return send_json(req, "{\"error\":\"no light online\"}");
    }

    /* Parse command (simple string search, no JSON parser needed) */
    bool ok = false;
    if (strstr(body, "\"toggle\"")) {
        ok = sendToType(DeviceType::LIGHT, static_cast<uint8_t>(FnLight::TOGGLE));
    } else if (strstr(body, "\"on\"")) {
        ok = sendToType(DeviceType::LIGHT, static_cast<uint8_t>(FnLight::ON));
    } else if (strstr(body, "\"off\"")) {
        ok = sendToType(DeviceType::LIGHT, static_cast<uint8_t>(FnLight::OFF));
    } else if (strstr(body, "\"level\"")) {
        char* vp = strstr(body, "\"value\"");
        if (vp) {
            int val = 0;
            sscanf(vp, "\"value\":%d", &val);
            if (val < 0) {
                val = 0;
            }
            if (val > BRIGHTNESS_MAX) {
                val = BRIGHTNESS_MAX;
            }
            const uint8_t level = static_cast<uint8_t>(val);
            ok = sendToType(DeviceType::LIGHT, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS),
                            &level, 1);
        }
    } else {
        return send_json(req, "{\"error\":\"unknown command\"}");
    }

    /* Report what actually happened. The old handler always claimed success,
     * so a dashboard button looked like it worked even when the send failed on
     * every transport. */
    return send_json(req, ok ? "{\"ok\":true}" : "{\"error\":\"send failed\"}");
}

/* ═══════════════════════════════════════════════════════════════════════════
 * GET /api/sensor → latest readings
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief GET /api/sensor — cached temperature/humidity readings.
 */
static esp_err_t handle_sensor(httpd_req_t* req) {
    const uint16_t uid        = firstOnlineOfType(DeviceType::SENSOR);
    const DeviceEntry* sensor = DeviceDirectory::instance().find(uid);
    char buf[160];
    snprintf(buf, sizeof(buf), "{\"temp\":%.1f,\"humidity\":%.1f,\"name\":\"%s\",\"online\":%s}",
             cached_temp, cached_humidity, sensor ? sensor->name : "No sensor",
             sensor ? "true" : "false");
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

    if (!uidIsAssignable(firstOnlineOfType(DeviceType::GARAGE_DOOR))) {
        return send_json(req, "{\"error\":\"no garage online\"}");
    }

    bool ok = false;
    if (strstr(body, "\"open\"")) {
        ok = sendToType(DeviceType::GARAGE_DOOR, static_cast<uint8_t>(FnGarage::OPEN));
    } else if (strstr(body, "\"close\"")) {
        ok = sendToType(DeviceType::GARAGE_DOOR, static_cast<uint8_t>(FnGarage::CLOSE));
    } else if (strstr(body, "\"stop\"")) {
        ok = sendToType(DeviceType::GARAGE_DOOR, static_cast<uint8_t>(FnGarage::STOP));
    } else {
        return send_json(req, "{\"error\":\"unknown command\"}");
    }

    return send_json(req, ok ? "{\"ok\":true}" : "{\"error\":\"send failed\"}");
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
    ap_cfg.ap.channel        = AP_CHANNEL;
    ap_cfg.ap.max_connection = AP_MAX_CONNECTIONS;

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));

    /* Create AP netif */
    esp_netif_create_default_wifi_ap();

    ESP_LOGI(TAG, "WiFi AP started: \"%s\" (192.168.4.1)", ssid);

    /* ── HTTP Server ───────────────────────────────────────────────── */
    httpd_config_t config   = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = WEB_MAX_URI_HANDLERS;
    config.stack_size       = WEB_HTTPD_STACK_SIZE;

    ESP_ERROR_CHECK(httpd_start(&server, &config));

    /* Register routes */
    httpd_uri_t uri_root    = {.uri = "/", .method = HTTP_GET, .handler = handle_root};
    httpd_uri_t uri_devices = {
            .uri = "/api/devices", .method = HTTP_GET, .handler = handle_devices};
    httpd_uri_t uri_light_get = {
            .uri = "/api/light", .method = HTTP_GET, .handler = handle_light_get};
    httpd_uri_t uri_light_post = {
            .uri = "/api/light", .method = HTTP_POST, .handler = handle_light_post};
    httpd_uri_t uri_sensor = {.uri = "/api/sensor", .method = HTTP_GET, .handler = handle_sensor};
    httpd_uri_t uri_garage = {
            .uri = "/api/garage", .method = HTTP_POST, .handler = handle_garage_post};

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
