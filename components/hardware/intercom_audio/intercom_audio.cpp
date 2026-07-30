#include "intercom_audio.h"

#include <cstdlib>
#include <cstring>

#include "driver/i2s_std.h"
#include "esp_log.h"

static const char* TAG = "IntercomAudio";

esp_err_t IntercomAudio::init(int mic_ws, int mic_sck, int mic_sd, int spk_bclk, int spk_lrc,
                              int spk_din) {
    if (_ready) {
        return ESP_OK;
    }

    /* ── Microphone: I2S_NUM_0 in RX ─────────────────────────────────── */
    i2s_chan_handle_t rx      = nullptr;
    i2s_chan_config_t rx_chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    rx_chan.auto_clear        = true;
    esp_err_t err             = i2s_new_channel(&rx_chan, nullptr, &rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mic channel: %s", esp_err_to_name(err));
        return err;
    }

    /*
     * The INMP441 puts 24 bits in a 32-bit slot, so the slot has to be 32 bits
     * wide even though only 16 are kept. Configuring 16-bit slots here is the
     * classic mistake: it "works" and produces noise.
     */
    i2s_std_config_t rx_cfg = {
            .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                            I2S_SLOT_MODE_MONO),
            .gpio_cfg =
                    {
                            .mclk         = I2S_GPIO_UNUSED,
                            .bclk         = static_cast<gpio_num_t>(mic_sck),
                            .ws           = static_cast<gpio_num_t>(mic_ws),
                            .dout         = I2S_GPIO_UNUSED,
                            .din          = static_cast<gpio_num_t>(mic_sd),
                            .invert_flags = {false, false, false},
                    },
    };
    err = i2s_channel_init_std_mode(rx, &rx_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mic std mode: %s", esp_err_to_name(err));
        i2s_del_channel(rx);
        return err;
    }

    /* ── Speaker: I2S_NUM_1 in TX ────────────────────────────────────── */
    i2s_chan_handle_t tx      = nullptr;
    i2s_chan_config_t tx_chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    tx_chan.auto_clear        = true;
    err                       = i2s_new_channel(&tx_chan, &tx, nullptr);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "speaker channel: %s", esp_err_to_name(err));
        i2s_del_channel(rx);
        return err;
    }

    i2s_std_config_t tx_cfg = {
            .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                            I2S_SLOT_MODE_MONO),
            .gpio_cfg =
                    {
                            .mclk         = I2S_GPIO_UNUSED,
                            .bclk         = static_cast<gpio_num_t>(spk_bclk),
                            .ws           = static_cast<gpio_num_t>(spk_lrc),
                            .dout         = static_cast<gpio_num_t>(spk_din),
                            .din          = I2S_GPIO_UNUSED,
                            .invert_flags = {false, false, false},
                    },
    };
    err = i2s_channel_init_std_mode(tx, &tx_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "speaker std mode: %s", esp_err_to_name(err));
        i2s_del_channel(rx);
        i2s_del_channel(tx);
        return err;
    }

    _rx        = rx;
    _tx        = tx;
    _ready     = true;
    _direction = AudioDirection::IDLE;
    ESP_LOGI(TAG, "audio ready, %d Hz mono, half duplex", AUDIO_SAMPLE_RATE);
    return ESP_OK;
}

void IntercomAudio::deinit() {
    if (!_ready) {
        return;
    }
    setDirection(AudioDirection::IDLE);
    if (_rx != nullptr) {
        i2s_del_channel(static_cast<i2s_chan_handle_t>(_rx));
        _rx = nullptr;
    }
    if (_tx != nullptr) {
        i2s_del_channel(static_cast<i2s_chan_handle_t>(_tx));
        _tx = nullptr;
    }
    _ready = false;
}

esp_err_t IntercomAudio::setDirection(AudioDirection direction) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (direction == _direction) {
        return ESP_OK;
    }

    /* Stop whatever is running first: both peripherals live at once is the
     * full-duplex case this component exists to avoid. */
    if (_direction == AudioDirection::LISTEN && _rx != nullptr) {
        i2s_channel_disable(static_cast<i2s_chan_handle_t>(_rx));
    } else if (_direction == AudioDirection::TALK && _tx != nullptr) {
        i2s_channel_disable(static_cast<i2s_chan_handle_t>(_tx));
    }

    esp_err_t err = ESP_OK;
    if (direction == AudioDirection::LISTEN) {
        err = i2s_channel_enable(static_cast<i2s_chan_handle_t>(_rx));
    } else if (direction == AudioDirection::TALK) {
        err = i2s_channel_enable(static_cast<i2s_chan_handle_t>(_tx));
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "direction switch failed: %s", esp_err_to_name(err));
        _direction = AudioDirection::IDLE;
        return err;
    }

    _direction = direction;
    if (direction != AudioDirection::LISTEN) {
        _input_level = 0;
    }
    return ESP_OK;
}

esp_err_t IntercomAudio::read(int16_t* out, size_t samples, size_t* got) {
    if (got != nullptr) {
        *got = 0;
    }
    if (!_ready || _direction != AudioDirection::LISTEN || out == nullptr || samples == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    /* The mic delivers 32-bit slots; read them and take the top 16 bits. */
    static int32_t raw[AUDIO_FRAME_SAMPLES];
    const size_t want = samples < AUDIO_FRAME_SAMPLES ? samples : AUDIO_FRAME_SAMPLES;

    size_t bytes_read   = 0;
    const esp_err_t err = i2s_channel_read(static_cast<i2s_chan_handle_t>(_rx), raw,
                                           want * sizeof(int32_t), &bytes_read, 100);
    if (err != ESP_OK) {
        return err;
    }

    const size_t count = bytes_read / sizeof(int32_t);
    int32_t peak       = 0;
    for (size_t i = 0; i < count; i++) {
        /* >> 16 keeps the top 16 bits of the 24-bit sample, which is the
         * usual conversion for this part. */
        const int16_t sample = static_cast<int16_t>(raw[i] >> 16);
        out[i]               = sample;
        const int32_t mag    = sample < 0 ? -static_cast<int32_t>(sample) : sample;
        if (mag > peak) {
            peak = mag;
        }
    }

    _input_level = static_cast<uint8_t>((peak * 100) / 32767);
    if (got != nullptr) {
        *got = count;
    }
    return ESP_OK;
}

esp_err_t IntercomAudio::write(const int16_t* samples, size_t count, size_t* written) {
    if (written != nullptr) {
        *written = 0;
    }
    if (!_ready || _direction != AudioDirection::TALK || samples == nullptr || count == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    static int16_t scaled[AUDIO_FRAME_SAMPLES];
    const size_t want = count < AUDIO_FRAME_SAMPLES ? count : AUDIO_FRAME_SAMPLES;
    for (size_t i = 0; i < want; i++) {
        scaled[i] = static_cast<int16_t>((static_cast<int32_t>(samples[i]) * _volume) / 100);
    }

    size_t bytes_written = 0;
    const esp_err_t err  = i2s_channel_write(static_cast<i2s_chan_handle_t>(_tx), scaled,
                                             want * sizeof(int16_t), &bytes_written, 100);
    if (written != nullptr) {
        *written = bytes_written / sizeof(int16_t);
    }
    return err;
}

void IntercomAudio::setVolume(uint8_t percent) {
    _volume = percent > 100 ? 100 : percent;
}
