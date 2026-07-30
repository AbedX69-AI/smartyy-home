#include "camera.h"

#include <cstring>

#include "esp_log.h"

static const char* TAG = "Camera";

esp_err_t Camera::init(framesize_t frame_size, int jpeg_quality) {
    if (_ready) {
        return ESP_OK;
    }

    camera_config_t cfg = {};
    cfg.pin_pwdn        = CAM_PIN_PWDN;
    cfg.pin_reset       = CAM_PIN_RESET;
    cfg.pin_xclk        = CAM_PIN_XCLK;
    cfg.pin_sccb_sda    = CAM_PIN_SIOD;
    cfg.pin_sccb_scl    = CAM_PIN_SIOC;
    cfg.pin_d7          = CAM_PIN_D7;
    cfg.pin_d6          = CAM_PIN_D6;
    cfg.pin_d5          = CAM_PIN_D5;
    cfg.pin_d4          = CAM_PIN_D4;
    cfg.pin_d3          = CAM_PIN_D3;
    cfg.pin_d2          = CAM_PIN_D2;
    cfg.pin_d1          = CAM_PIN_D1;
    cfg.pin_d0          = CAM_PIN_D0;
    cfg.pin_vsync       = CAM_PIN_VSYNC;
    cfg.pin_href        = CAM_PIN_HREF;
    cfg.pin_pclk        = CAM_PIN_PCLK;
    cfg.xclk_freq_hz    = 20000000;
    cfg.ledc_timer      = LEDC_TIMER_0;
    cfg.ledc_channel    = LEDC_CHANNEL_0;
    cfg.pixel_format    = PIXFORMAT_JPEG;
    cfg.frame_size      = frame_size;
    cfg.jpeg_quality    = jpeg_quality;

    /*
     * Two buffers, grabbed latest-first. One buffer stalls the sensor while a
     * frame is being sent; more than two costs PSRAM for no gain at these
     * frame rates. LATEST means a slow client gets current frames rather than
     * falling further behind on a queue of stale ones.
     */
    cfg.fb_count    = 2;
    cfg.fb_location = CAMERA_FB_IN_PSRAM;
    cfg.grab_mode   = CAMERA_GRAB_LATEST;

    const esp_err_t err = esp_camera_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_camera_init failed: %s", esp_err_to_name(err));
        return err;
    }

    _ready      = true;
    _frame_size = frame_size;
    ESP_LOGI(TAG, "camera up, frame size %d, quality %d", static_cast<int>(frame_size),
             jpeg_quality);
    return ESP_OK;
}

void Camera::deinit() {
    if (!_ready) {
        return;
    }
    esp_camera_deinit();
    _ready = false;
}

camera_fb_t* Camera::capture() {
    if (!_ready) {
        return nullptr;
    }
    camera_fb_t* frame = esp_camera_fb_get();
    if (frame == nullptr) {
        ESP_LOGW(TAG, "frame grab failed");
    }
    return frame;
}

void Camera::release(camera_fb_t* frame) {
    if (frame != nullptr) {
        esp_camera_fb_return(frame);
    }
}

esp_err_t Camera::captureGray(uint8_t* out, int out_w, int out_h) {
    if (!_ready || out == nullptr || out_w <= 0 || out_h <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    CameraFrame frame(*this);
    if (!frame) {
        return ESP_FAIL;
    }

    /*
     * Only GRAYSCALE is handled directly. Decoding JPEG every frame purely to
     * look for motion would cost more CPU than the feature is worth, so a unit
     * that wants motion detection runs the sensor in GRAYSCALE and switches to
     * JPEG only while streaming.
     */
    if (frame->format != PIXFORMAT_GRAYSCALE) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    const int src_w = static_cast<int>(frame->width);
    const int src_h = static_cast<int>(frame->height);
    if (src_w < out_w || src_h < out_h) {
        return ESP_ERR_INVALID_SIZE;
    }

    /* Nearest-neighbour decimation. Motion detection averages into a coarse
     * grid anyway, so anything fancier would be thrown away. */
    for (int y = 0; y < out_h; y++) {
        const int sy = y * src_h / out_h;
        for (int x = 0; x < out_w; x++) {
            const int sx       = x * src_w / out_w;
            out[y * out_w + x] = frame->buf[static_cast<size_t>(sy) * src_w + sx];
        }
    }
    return ESP_OK;
}

void Camera::setOrientation(bool vertical_flip, bool horizontal_mirror) {
    if (!_ready) {
        return;
    }
    sensor_t* sensor = esp_camera_sensor_get();
    if (sensor == nullptr) {
        return;
    }
    sensor->set_vflip(sensor, vertical_flip ? 1 : 0);
    sensor->set_hmirror(sensor, horizontal_mirror ? 1 : 0);
}

void Camera::setExposure(int value) {
    if (!_ready) {
        return;
    }
    sensor_t* sensor = esp_camera_sensor_get();
    if (sensor == nullptr) {
        return;
    }
    if (value <= 0) {
        sensor->set_exposure_ctrl(sensor, 1); /* auto */
        return;
    }
    sensor->set_exposure_ctrl(sensor, 0);
    sensor->set_aec_value(sensor, value);
}
