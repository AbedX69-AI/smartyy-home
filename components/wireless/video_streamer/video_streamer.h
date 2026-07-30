/*
 * =============================================================================
 * FILE:        video_streamer.h
 * COMPONENT:   video_streamer
 * DESCRIPTION: MJPEG-over-HTTP streaming for the doorbell camera.
 * =============================================================================
 *
 * !! NOT COMPILE-VERIFIED !!
 * Written against the documented esp_http_server API; never built or run.
 *
 * WHY MJPEG
 * ---------
 * It is a sequence of JPEGs in a multipart response. No codec, no negotiation,
 * no signalling — every browser and every HTTP client already renders it in an
 * <img> tag. The cost is bandwidth: no inter-frame compression, so a VGA
 * stream is a few hundred KB/s. For a doorbell that streams for thirty seconds
 * when someone calls, that is the right trade. WebRTC would be smaller and
 * enormously more work.
 *
 * ENDPOINTS
 * ---------
 *   GET /stream    multipart/x-mixed-replace, one JPEG per part
 *   GET /snapshot  a single JPEG
 *   GET /status    JSON: streaming, clients, frames sent
 *
 * ACCESS CONTROL
 * --------------
 * A camera pointed at your front door is not public. The server refuses every
 * request without the token set by `setAccessToken()`, supplied as
 * `?token=...`. It is a bearer secret in a query string, which is weak — see
 * the note on setAccessToken().
 *
 * ONE CLIENT
 * ----------
 * MAX_STREAM_CLIENTS is 2. Each streaming client pins a socket and competes
 * for frames; on an ESP32-S3 already doing ESP-NOW and audio, more than a
 * couple turns into dropped frames everywhere rather than a good stream for
 * anyone.
 * =============================================================================
 */

#ifndef VIDEO_STREAMER_H
#define VIDEO_STREAMER_H

#include <cstdint>

#include "camera.h"
#include "esp_err.h"
#include "esp_http_server.h"

/** Concurrent streaming clients before new ones are refused. */
#define MAX_STREAM_CLIENTS 2

/** Longest a single stream may run before the server closes it. */
#define STREAM_MAX_SECONDS 300

class VideoStreamer {
public:
    explicit VideoStreamer(Camera& camera) : _camera(camera) {}
    VideoStreamer(const VideoStreamer&)            = delete;
    VideoStreamer& operator=(const VideoStreamer&) = delete;

    /**
     * @brief Start the HTTP server.
     * @param port  TCP port. 81 keeps it clear of the controller's own server.
     */
    esp_err_t start(uint16_t port = 81);
    void stop();

    bool isRunning() const { return _server != nullptr; }
    uint8_t clientCount() const { return _clients; }
    uint32_t framesSent() const { return _frames_sent; }

    /**
     * @brief Require this token on every request.
     *
     * Passed as `?token=...` because an <img src> cannot set a header — the
     * same constraint as the app's WebSocket. That means the token lands in
     * browser history and any proxy log, so it must be per-install, revocable,
     * and never the same secret as anything else. Empty disables the check,
     * which is only reasonable on a bench.
     */
    void setAccessToken(const char* token);

    /** @brief Whether at least one client is currently streaming. */
    bool isStreaming() const { return _clients > 0; }

private:
    static esp_err_t streamHandler(httpd_req_t* req);
    static esp_err_t snapshotHandler(httpd_req_t* req);
    static esp_err_t statusHandler(httpd_req_t* req);

    /** @brief Check `?token=` against the configured one. */
    bool authorise(httpd_req_t* req) const;

    Camera& _camera;
    httpd_handle_t _server = nullptr;
    uint8_t _clients       = 0;
    uint32_t _frames_sent  = 0;
    char _token[65]        = {0};
};

#endif /* VIDEO_STREAMER_H */
