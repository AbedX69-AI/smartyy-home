/*
 * =============================================================================
 * FILE:        provision_portal.cpp
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * =============================================================================
 */

#include "provision_portal.h"
#include "room_registry.h"   /* ROOM_NAME_LEN */
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include <cstdio>
#include <cstring>

static const char* TAG = "Provision";

/* =============================================================================
 * HTML PAGES
 * ========================================================================== */

/**
 * @brief Map a DeviceRole to a human-readable string for the portal page.
 */
static const char* roleStr(DeviceRole r) {
    switch (r) {
        case DeviceRole::LIGHT:   return "Light";
        case DeviceRole::SENSOR:  return "Sensor";
        case DeviceRole::SOCKET:  return "Socket";
        case DeviceRole::GARAGE:  return "Garage Door";
        case DeviceRole::CAMERA:  return "Camera";
        case DeviceRole::AUDIO:   return "Speaker";
        default:                  return "Device";
    }
}

static char config_page[2048];

/**
 * @brief Render the provisioning HTML form into config_page.
 *
 * @param role Device role (used for page title/defaults).
 * @param mac  Device MAC shown on the page.
 */
static void buildConfigPage(DeviceRole role, const uint8_t mac[6]) {
    snprintf(config_page, sizeof(config_page),
R"html(<!DOCTYPE html>
<html><head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Setup</title>
<style>
*{box-sizing:border-box;margin:0;padding:0}
body{font-family:-apple-system,sans-serif;background:#0f0f1a;color:#e0e0e0;
  display:flex;justify-content:center;padding:20px}
.card{background:#1a1a2e;border-radius:16px;padding:24px;max-width:360px;width:100%%}
h1{font-size:20px;margin-bottom:4px;color:#fff}
.sub{color:#888;font-size:13px;margin-bottom:20px}
.info{background:#111;border-radius:8px;padding:12px;margin-bottom:16px}
.info span{color:#888;font-size:12px}
.info b{color:#7c5cff}
label{display:block;color:#888;font-size:13px;margin-bottom:4px;margin-top:12px}
input[type=text]{width:100%%;padding:10px 12px;border:1px solid #333;
  border-radius:8px;background:#111;color:#fff;font-size:15px;outline:none}
input:focus{border-color:#7c5cff}
button{width:100%%;padding:14px;border:none;border-radius:10px;
  background:#7c5cff;color:#fff;font-size:16px;font-weight:600;
  cursor:pointer;margin-top:20px}
button:active{background:#6a4de0}
.ok{text-align:center;padding:40px 0}
.ok h2{color:#00ff88;margin-bottom:8px}
</style>
</head><body>
<div class="card">
<h1>Configure Your Device</h1>
<div class="sub">Smart Home Setup</div>
<div class="info">
  <span>Type:</span> <b>%s</b><br>
  <span>MAC:</span> <b>%02X:%02X:%02X:%02X:%02X:%02X</b>
</div>
<form action="/save" method="POST">
  <label>Device Name</label>
  <input type="text" name="name" placeholder="e.g. Kitchen Light" maxlength="15" required autofocus>
  <label>Room (optional)</label>
  <input type="text" name="room" placeholder="e.g. Kitchen" maxlength="15">
  <button type="submit">Save &amp; Connect</button>
</form>
</div>
</body></html>)html",
        roleStr(role),
        mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static const char SUCCESS_PAGE[] = R"html(<!DOCTYPE html>
<html><head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Done</title>
<style>
*{box-sizing:border-box;margin:0;padding:0}
body{font-family:-apple-system,sans-serif;background:#0f0f1a;color:#e0e0e0;
  display:flex;justify-content:center;align-items:center;min-height:100vh}
.card{background:#1a1a2e;border-radius:16px;padding:40px;text-align:center}
h1{color:#00ff88;font-size:24px;margin-bottom:8px}
p{color:#888}
</style>
</head><body>
<div class="card">
<h1>&#10003; Configured!</h1>
<p>Device will reboot and join the network.</p>
<p style="margin-top:12px;font-size:13px">You can disconnect from this WiFi now.</p>
</div>
</body></html>)html";

/* =============================================================================
 * SINGLETON
 * ========================================================================== */

ProvisionPortal& ProvisionPortal::instance() {
    static ProvisionPortal inst;
    return inst;
}

ProvisionPortal::ProvisionPortal()
    : _server(nullptr)
    , _role(DeviceRole::UNKNOWN)
    , _configured(false)
{
    memset(_mac, 0, sizeof(_mac));
}

bool ProvisionPortal::needsProvisioning() {
    return !ConfigStore::instance().getBool("provisioned", false);
}

esp_err_t ProvisionPortal::getDeviceName(char* out, size_t max_len) {
    return ConfigStore::instance().getString("prov_name", out, max_len, "Device")
           == ESP_OK ? ESP_OK : ESP_FAIL;
}

esp_err_t ProvisionPortal::getRoomName(char* out, size_t max_len) {
    return ConfigStore::instance().getString("prov_room", out, max_len, "")
           == ESP_OK ? ESP_OK : ESP_FAIL;
}

void ProvisionPortal::resetProvisioning() {
    ConfigStore& cfg = ConfigStore::instance();
    cfg.eraseKey("provisioned");
    cfg.eraseKey("prov_name");
    cfg.eraseKey("prov_room");
    ESP_LOGW(TAG, "Provisioning reset");
}

/* =============================================================================
 * WIFI AP
 * ========================================================================== */

void ProvisionPortal::startAP() {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));

    /* Get MAC for AP name */
    esp_wifi_get_mac(WIFI_IF_AP, _mac);

    char ssid[32];
    snprintf(ssid, sizeof(ssid), "SmartHome-%02X%02X", _mac[4], _mac[5]);

    wifi_config_t ap_cfg = {};
    strncpy((char*)ap_cfg.ap.ssid, ssid, sizeof(ap_cfg.ap.ssid));
    ap_cfg.ap.ssid_len = strlen(ssid);
    ap_cfg.ap.authmode = WIFI_AUTH_OPEN;  /* No password for easy setup */
    ap_cfg.ap.channel = 1;
    ap_cfg.ap.max_connection = 2;

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "╔══════════════════════════════════════════╗");
    ESP_LOGI(TAG, "║  PROVISIONING PORTAL ACTIVE               ║");
    ESP_LOGI(TAG, "║  Connect to WiFi: \"%s\"          ║", ssid);
    ESP_LOGI(TAG, "║  Open: http://192.168.4.1                 ║");
    ESP_LOGI(TAG, "╚══════════════════════════════════════════╝");
}

/* =============================================================================
 * HTTP HANDLERS
 * ========================================================================== */

esp_err_t ProvisionPortal::handleRoot(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_sendstr(req, config_page);
}

esp_err_t ProvisionPortal::handleSubmit(httpd_req_t* req) {
    char body[256] = {};
    int received = httpd_req_recv(req, body, sizeof(body) - 1);
    if (received <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No data");
        return ESP_FAIL;
    }

    /* Parse form: name=Kitchen+Light&room=Kitchen */
    char name[DEVICE_NAME_LEN] = {};
    char room[ROOM_NAME_LEN] = {};

    /* Simple URL-decode parser */
    auto extractParam = [](const char* body, const char* key,
                            char* out, size_t max_len) {
        char search[32];
        snprintf(search, sizeof(search), "%s=", key);
        const char* start = strstr(body, search);
        if (!start) return;
        start += strlen(search);
        const char* end = strchr(start, '&');
        size_t len = end ? (size_t)(end - start) : strlen(start);
        if (len >= max_len) len = max_len - 1;
        memcpy(out, start, len);
        out[len] = '\0';

        /* URL decode '+' → space */
        for (size_t i = 0; i < len; i++) {
            if (out[i] == '+') out[i] = ' ';
        }
    };

    extractParam(body, "name", name, sizeof(name));
    extractParam(body, "room", room, sizeof(room));

    if (strlen(name) == 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Name required");
        return ESP_FAIL;
    }

    /* Save to NVS */
    ConfigStore& cfg = ConfigStore::instance();
    cfg.setString("prov_name", name);
    if (strlen(room) > 0) cfg.setString("prov_room", room);
    cfg.setBool("provisioned", true);

    ESP_LOGI(TAG, "Provisioned! Name=\"%s\" Room=\"%s\"", name, room);

    /* Send success page */
    httpd_resp_set_type(req, "text/html");
    httpd_resp_sendstr(req, SUCCESS_PAGE);

    /* Flag for main loop to reboot */
    ProvisionPortal::instance()._configured = true;

    return ESP_OK;
}

esp_err_t ProvisionPortal::handleCaptiveRedirect(httpd_req_t* req) {
    /* Redirect all unknown URLs to root (captive portal trick) */
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_sendstr(req, "Redirecting...");
    return ESP_OK;
}

/* =============================================================================
 * HTTP SERVER
 * ========================================================================== */

void ProvisionPortal::startHTTP() {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 8;
    config.stack_size = 8192;
    /* Capture all unregistered URIs for captive portal redirect */
    config.uri_match_fn = httpd_uri_match_wildcard;

    ESP_ERROR_CHECK(httpd_start(&_server, &config));

    httpd_uri_t uri_root = {
        .uri = "/", .method = HTTP_GET, .handler = handleRoot
    };
    httpd_uri_t uri_save = {
        .uri = "/save", .method = HTTP_POST, .handler = handleSubmit
    };
    /* Wildcard catch-all for captive portal */
    httpd_uri_t uri_catch = {
        .uri = "/*", .method = HTTP_GET, .handler = handleCaptiveRedirect
    };

    httpd_register_uri_handler(_server, &uri_root);
    httpd_register_uri_handler(_server, &uri_save);
    httpd_register_uri_handler(_server, &uri_catch);
}

/* =============================================================================
 * BEGIN (blocking until configured)
 * ========================================================================== */

esp_err_t ProvisionPortal::begin(DeviceRole role) {
    _role = role;
    _configured = false;

    startAP();
    buildConfigPage(role, _mac);
    startHTTP();

    ESP_LOGI(TAG, "Waiting for user to configure via phone...");

    /* Block until user submits the form */
    while (!_configured) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    /* Clean up */
    httpd_stop(_server);
    _server = nullptr;

    ESP_LOGI(TAG, "Provisioning complete. Rebooting in 2 seconds...");
    vTaskDelay(pdMS_TO_TICKS(2000));
    esp_restart();

    return ESP_OK;  /* Never reached */
}
