/*
 * =============================================================================
 * FILE:        camera.h
 * COMPONENT:   camera
 * DESCRIPTION: Thin wrapper over Espressif's esp32-camera driver.
 * =============================================================================
 *
 * Target: XIAO ESP32-S3 Sense (OV2640). The pin map below is that board's;
 * another module means another pin map and nothing else.
 *
 * !! NOT COMPILE-VERIFIED !!
 * There is no ESP-IDF toolchain in the development environment and no camera
 * to point at anything. This is written against the documented esp32-camera
 * API and has never been built or run. Treat the first flash as the first
 * test. The logic that *can* be tested without hardware was deliberately kept
 * out of here — see components/system/motion_detector.
 *
 * DEPENDENCY
 * ----------
 * Needs `espressif/esp32-camera` from the component registry:
 *
 *     idf.py add-dependency "espressif/esp32-camera^2.0.4"
 *
 * FRAME BUFFER OWNERSHIP
 * ----------------------
 * `capture()` hands back a pointer the driver owns. It MUST be returned with
 * `release()` or the pool runs dry after a handful of frames and capture
 * starts failing. RAII wrapper `CameraFrame` does that for you; prefer it.
 * =============================================================================
 */

#ifndef CAMERA_H
#define CAMERA_H

#include <cstddef>
#include <cstdint>

#include "esp_camera.h"
#include "esp_err.h"

/* ─── XIAO ESP32-S3 Sense pin map ────────────────────────────────────────── */
#define CAM_PIN_PWDN  (-1)
#define CAM_PIN_RESET (-1)
#define CAM_PIN_XCLK  10
#define CAM_PIN_SIOD  40
#define CAM_PIN_SIOC  39
#define CAM_PIN_D7    48
#define CAM_PIN_D6    11
#define CAM_PIN_D5    12
#define CAM_PIN_D4    14
#define CAM_PIN_D3    16
#define CAM_PIN_D2    18
#define CAM_PIN_D1    17
#define CAM_PIN_D0    15
#define CAM_PIN_VSYNC 38
#define CAM_PIN_HREF  47
#define CAM_PIN_PCLK  13

class Camera {
public:
    Camera()                         = default;
    Camera(const Camera&)            = delete;
    Camera& operator=(const Camera&) = delete;

    /**
     * @brief Bring the sensor up.
     *
     * @param frame_size  FRAMESIZE_VGA and below stream comfortably; higher
     *                    resolutions are for snapshots.
     * @param jpeg_quality 10..63, lower is better quality and a bigger frame.
     *
     * @retval ESP_OK
     * @retval ESP_ERR_NOT_FOUND  No sensor responded — check the ribbon.
     * @retval ESP_ERR_NO_MEM     No PSRAM. The driver needs it for anything
     *                            above QVGA; the board must have it enabled.
     */
    esp_err_t init(framesize_t frame_size = FRAMESIZE_VGA, int jpeg_quality = 12);

    /** @brief Power the sensor down. Safe to call when never started. */
    void deinit();

    bool isReady() const { return _ready; }

    /**
     * @brief Grab a JPEG frame. Must be released.
     * @return nullptr if not ready or the grab failed.
     */
    camera_fb_t* capture();

    /** @brief Give a frame back to the driver's pool. Null-safe. */
    void release(camera_fb_t* frame);

    /**
     * @brief Grab a frame as 8-bit grayscale, for motion detection.
     *
     * Converts from the configured pixel format into @p out. Kept separate
     * from capture() because motion detection wants luminance, not JPEG, and
     * decoding JPEG per frame on-device would cost more than the feature.
     *
     * @param out       Caller's buffer, at least @p out_w * @p out_h bytes.
     * @param out_w     Requested width; the frame is decimated to fit.
     * @param out_h     Requested height.
     * @return ESP_OK, or an error if no frame or the format is unsupported.
     */
    esp_err_t captureGray(uint8_t* out, int out_w, int out_h);

    /** @brief Flip/mirror, for a unit mounted upside down. */
    void setOrientation(bool vertical_flip, bool horizontal_mirror);

    /** @brief 0 = auto. Otherwise 0..1200 in sensor units. */
    void setExposure(int value);

    framesize_t frameSize() const { return _frame_size; }

private:
    bool _ready             = false;
    framesize_t _frame_size = FRAMESIZE_VGA;
};

/**
 * @brief RAII holder for a frame buffer.
 *
 * The driver's pool is small — three buffers by default — and a leaked frame
 * is not obvious: capture simply starts returning null a few seconds later,
 * usually in a different function. Use this rather than remembering.
 *
 *     CameraFrame frame(camera);
 *     if (frame) { send(frame->buf, frame->len); }
 */
class CameraFrame {
public:
    explicit CameraFrame(Camera& camera) : _camera(camera), _frame(camera.capture()) {}
    ~CameraFrame() { _camera.release(_frame); }

    CameraFrame(const CameraFrame&)            = delete;
    CameraFrame& operator=(const CameraFrame&) = delete;

    explicit operator bool() const { return _frame != nullptr; }
    camera_fb_t* operator->() const { return _frame; }
    camera_fb_t* get() const { return _frame; }

private:
    Camera& _camera;
    camera_fb_t* _frame;
};

#endif /* CAMERA_H */
