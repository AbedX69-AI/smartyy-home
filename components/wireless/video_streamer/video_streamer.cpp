#include "video_streamer.h"

#include <cstring>

#include "esp_log.h"
#include "esp_timer.h"

static const char* TAG = "VideoStream";

/* multipart/x-mixed-replace: one JPEG per part, boundary between them. */
static const char* STREAM_CONTENT_TYPE = "multipart/x-mixed-replace;boundary=smartyyframe";
static const char* STREAM_BOUNDARY     = "\r\n--smartyyframe\r\n";
static const char* STREAM_PART_HEADER  = "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";

esp_err_t VideoStreamer::start(uint16_t port) {
    if (_server != nullptr) {
        return ESP_OK;
    }

    httpd_config_t cfg   = HTTPD_DEFAULT_CONFIG();
    cfg.server_port      = port;
    cfg.ctrl_port        = static_cast<uint16_t>(port + 1000);
    cfg.max_uri_handlers = 4;
    cfg.stack_size       = 8192;

    /*
     * A streaming response never returns, so it holds its socket for as long
     * as the client watches. Without headroom here, one viewer makes /snapshot
     * and /status unreachable.
     */
    cfg.max_open_sockets = MAX_STREAM_CLIENTS + 3;
    cfg.lru_purge_enable = true;

    const esp_err_t err = httpd_start(&_server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        _server = nullptr;
        return err;
    }

    httpd_uri_t stream_uri   = {"/stream", HTTP_GET, streamHandler, this};
    httpd_uri_t snapshot_uri = {"/snapshot", HTTP_GET, snapshotHandler, this};
    httpd_uri_t status_uri   = {"/status", HTTP_GET, statusHandler, this};

    httpd_register_uri_handler(_server, &stream_uri);
    httpd_register_uri_handler(_server, &snapshot_uri);
    httpd_register_uri_handler(_server, &status_uri);

    ESP_LOGI(TAG, "streaming server on port %u", port);
    return ESP_OK;
}

void VideoStreamer::stop() {
    if (_server == nullptr) {
        return;
    }
    httpd_stop(_server);
    _server  = nullptr;
    _clients = 0;
}

void VideoStreamer::setAccessToken(const char* token) {
    if (token == nullptr) {
        _token[0] = '\0';
        return;
    }
    strncpy(_token, token, sizeof(_token) - 1);
    _token[sizeof(_token) - 1] = '\0';
}

bool VideoStreamer::authorise(httpd_req_t* req) const {
    if (_token[0] == '\0') {
        return true; /* no token configured: bench mode */
    }

    char query[128];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        return false;
    }

    char supplied[65];
    if (httpd_query_key_value(query, "token", supplied, sizeof(supplied)) != ESP_OK) {
        return false;
    }

    /*
     * Constant-time compare. The window is tiny over a network, but the whole
     * cost is a loop that does not exit early, so there is no reason to leak
     * the comparison at all.
     */
    const size_t expected_len = strlen(_token);
    const size_t supplied_len = strlen(supplied);
    unsigned char diff        = static_cast<unsigned char>(expected_len ^ supplied_len);
    for (size_t i = 0; i < expected_len; i++) {
        diff = static_cast<unsigned char>(diff |
                                          (_token[i] ^ (i < supplied_len ? supplied[i] : 0)));
    }
    return diff == 0;
}

esp_err_t VideoStreamer::streamHandler(httpd_req_t* req) {
    auto* self = static_cast<VideoStreamer*>(req->user_ctx);

    if (!self->authorise(req)) {
        httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Bad or missing token");
        return ESP_FAIL;
    }

    if (self->_clients >= MAX_STREAM_CLIENTS) {
        httpd_resp_send_err(req, HTTPD_503_SERVICE_UNAVAILABLE, "Too many viewers");
        return ESP_FAIL;
    }

    esp_err_t err = httpd_resp_set_type(req, STREAM_CONTENT_TYPE);
    if (err != ESP_OK) {
        return err;
    }
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");

    self->_clients++;
    const int64_t started_us = esp_timer_get_time();
    ESP_LOGI(TAG, "viewer joined (%u total)", self->_clients);

    char part_header[64];
    while (true) {
        /*
         * A doorbell stream that is never closed holds a socket and keeps the
         * camera running forever — someone leaves a tab open and the unit
         * never sleeps. Cap it; the client can simply reconnect.
         */
        if (esp_timer_get_time() - started_us >
            static_cast<int64_t>(STREAM_MAX_SECONDS) * 1000000) {
            ESP_LOGI(TAG, "stream hit its time limit, closing");
            break;
        }

        CameraFrame frame(self->_camera);
        if (!frame) {
            break;
        }

        const int header_len = snprintf(part_header, sizeof(part_header), STREAM_PART_HEADER,
                                        static_cast<unsigned>(frame->len));

        if (httpd_resp_send_chunk(req, STREAM_BOUNDARY, strlen(STREAM_BOUNDARY)) != ESP_OK ||
            httpd_resp_send_chunk(req, part_header, header_len) != ESP_OK ||
            httpd_resp_send_chunk(req, reinterpret_cast<const char*>(frame->buf), frame->len) !=
                    ESP_OK) {
            break; /* client went away — the normal way a stream ends */
        }

        self->_frames_sent++;
    }

    self->_clients--;
    ESP_LOGI(TAG, "viewer left (%u remaining)", self->_clients);

    /* Terminate the chunked response so the socket is reusable. */
    httpd_resp_send_chunk(req, nullptr, 0);
    return ESP_OK;
}

esp_err_t VideoStreamer::snapshotHandler(httpd_req_t* req) {
    auto* self = static_cast<VideoStreamer*>(req->user_ctx);

    if (!self->authorise(req)) {
        httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Bad or missing token");
        return ESP_FAIL;
    }

    CameraFrame frame(self->_camera);
    if (!frame) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Camera capture failed");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=snapshot.jpg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    return httpd_resp_send(req, reinterpret_cast<const char*>(frame->buf), frame->len);
}

esp_err_t VideoStreamer::statusHandler(httpd_req_t* req) {
    auto* self = static_cast<VideoStreamer*>(req->user_ctx);

    if (!self->authorise(req)) {
        httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Bad or missing token");
        return ESP_FAIL;
    }

    char body[128];
    snprintf(body, sizeof(body),
             "{\"streaming\":%s,\"clients\":%u,\"frames_sent\":%lu,\"uptime_s\":%lld}",
             self->_clients > 0 ? "true" : "false", self->_clients,
             static_cast<unsigned long>(self->_frames_sent), esp_timer_get_time() / 1000000);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}
