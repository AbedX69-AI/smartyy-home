#include "cloud_relay.h"

#include <cstdio>
#include <cstring>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char* TAG = "CloudRelay";

CloudRelay& CloudRelay::instance() {
    static CloudRelay relay;
    return relay;
}

esp_err_t CloudRelay::begin(const char* base_url, const char* device_uid, const char* device_key,
                            CloudRelayDispatchFn dispatch) {
    if (base_url == nullptr || device_uid == nullptr || device_key == nullptr ||
        dispatch == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }

    /*
     * HTTPS only, for the same reason as OTA: whoever can answer this poll can
     * operate the house. There is no insecure escape hatch here — unlike OTA,
     * there is no bench workflow that needs one.
     */
    if (strncmp(base_url, "https://", 8) != 0) {
        ESP_LOGE(TAG, "refusing a non-HTTPS cloud URL");
        return ESP_ERR_INVALID_ARG;
    }

    strncpy(_base_url, base_url, sizeof(_base_url) - 1);
    _base_url[sizeof(_base_url) - 1] = '\0';

    /* Trailing slash would produce "//gateway/pending". */
    size_t len = strlen(_base_url);
    while (len > 0 && _base_url[len - 1] == '/') {
        _base_url[--len] = '\0';
    }

    strncpy(_uid, device_uid, sizeof(_uid) - 1);
    _uid[sizeof(_uid) - 1] = '\0';
    strncpy(_key, device_key, sizeof(_key) - 1);
    _key[sizeof(_key) - 1] = '\0';

    _dispatch = dispatch;
    _ready    = true;
    _last_us  = 0; /* poll on the first update() rather than after a full interval */

    ESP_LOGI(TAG, "relay configured for %s as %s", _base_url, _uid);
    return ESP_OK;
}

uint8_t CloudRelay::update() {
    if (!_ready) {
        return 0;
    }
    const int64_t now = esp_timer_get_time();
    if (_last_us != 0 && now - _last_us < static_cast<int64_t>(CLOUD_RELAY_POLL_MS) * 1000) {
        return 0;
    }
    _last_us = now;
    return pollNow();
}

uint8_t CloudRelay::pollNow() {
    if (!_ready) {
        return 0;
    }

    char url[192];
    snprintf(url, sizeof(url), "%s/gateway/pending", _base_url);

    esp_http_client_config_t cfg = {};
    cfg.url                      = url;
    cfg.timeout_ms               = CLOUD_RELAY_TIMEOUT_MS;
    cfg.crt_bundle_attach        = esp_crt_bundle_attach;
    cfg.method                   = HTTP_METHOD_GET;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == nullptr) {
        _connected = false;
        return 0;
    }

    esp_http_client_set_header(client, "X-Device-Uid", _uid);
    esp_http_client_set_header(client, "X-Device-Key", _key);

    _polls++;

    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        /* Debug, not warning: being offline is normal for a house with a
         * flaky uplink, and a warning per 10 s would drown the log. */
        ESP_LOGD(TAG, "poll failed to connect: %s", esp_err_to_name(err));
        esp_http_client_cleanup(client);
        _connected = false;
        return 0;
    }

    esp_http_client_fetch_headers(client);
    const int status = esp_http_client_get_status_code(client);

    if (status != 200) {
        /* 401/403 is a configuration problem, not a connectivity one, and it
         * will not fix itself — say so loudly enough to be found. */
        ESP_LOGW(TAG, "gateway poll returned HTTP %d", status);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        _connected = false;
        return 0;
    }

    static char body[CLOUD_RELAY_MAX_BODY];
    const int read = esp_http_client_read(client, body, sizeof(body) - 1);
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (read <= 0) {
        _connected = false;
        return 0;
    }
    body[read] = '\0';
    _connected = true;

    static RelayCommand commands[RELAY_MAX_COMMANDS];
    const uint8_t count = relayParseBatch(body, commands, RELAY_MAX_COMMANDS);
    if (count == 0) {
        return 0;
    }

    static bool results[RELAY_MAX_COMMANDS];
    uint8_t delivered = 0;
    for (uint8_t i = 0; i < count; i++) {
        results[i] = _dispatch(commands[i]);
        if (results[i]) {
            delivered++;
            _relayed++;
        } else {
            _failures++;
            ESP_LOGW(TAG, "could not relay %s to %s", commands[i].cmd, commands[i].uid);
        }
    }

    acknowledge(commands, results, count);

    /*
     * The server caps a batch. If it had more, come back straight away rather
     * than making a house that has just come back online wait out the interval
     * for every batch.
     */
    if (relayBatchTruncated(body)) {
        _last_us = 0;
    }

    ESP_LOGI(TAG, "relayed %u of %u command(s)", delivered, count);
    return delivered;
}

void CloudRelay::acknowledge(const RelayCommand* commands, const bool* results, uint8_t count) {
    if (count == 0) {
        return;
    }

    /* Advisory: the commands are already ours. This exists so a relay that is
     * failing shows up server-side instead of disappearing, which is how the
     * whole path came to be broken without anyone noticing. */
    static char payload[2048];
    int at = snprintf(payload, sizeof(payload), "[");
    for (uint8_t i = 0; i < count; i++) {
        const int n = snprintf(payload + at, sizeof(payload) - at,
                               "%s{\"uid\":\"%s\",\"cmd\":\"%s\",\"ok\":%s}", i ? "," : "",
                               commands[i].uid, commands[i].cmd, results[i] ? "true" : "false");
        if (n <= 0 || static_cast<size_t>(at + n) >= sizeof(payload) - 2) {
            break; /* drop the tail rather than send malformed JSON */
        }
        at += n;
    }
    snprintf(payload + at, sizeof(payload) - at, "]");

    char url[192];
    snprintf(url, sizeof(url), "%s/gateway/ack", _base_url);

    esp_http_client_config_t cfg = {};
    cfg.url                      = url;
    cfg.timeout_ms               = CLOUD_RELAY_TIMEOUT_MS;
    cfg.crt_bundle_attach        = esp_crt_bundle_attach;
    cfg.method                   = HTTP_METHOD_POST;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == nullptr) {
        return;
    }
    esp_http_client_set_header(client, "X-Device-Uid", _uid);
    esp_http_client_set_header(client, "X-Device-Key", _key);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, payload, static_cast<int>(strlen(payload)));

    /* Best effort. A failed ack must never stop the relay working. */
    const esp_err_t err = esp_http_client_perform(client);
    if (err != ESP_OK) {
        ESP_LOGD(TAG, "ack failed: %s", esp_err_to_name(err));
    }
    esp_http_client_cleanup(client);
}
