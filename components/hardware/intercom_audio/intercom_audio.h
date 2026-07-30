/*
 * =============================================================================
 * FILE:        intercom_audio.h
 * COMPONENT:   intercom_audio
 * DESCRIPTION: Half-duplex two-way audio over I2S for the doorbell.
 * =============================================================================
 *
 * !! NOT COMPILE-VERIFIED !!
 * Written against the ESP-IDF v5.x `driver/i2s_std.h` API. Never built, never
 * run, never heard. Audio is the hardest thing here to get right blind: gain
 * staging and echo are judged by ear, and there is no ear in CI.
 *
 * HARDWARE
 * --------
 *   Microphone: INMP441 (I2S MEMS, 24-bit in a 32-bit slot)
 *   Speaker:    MAX98357A (I2S class-D amplifier)
 *
 * WHY HALF DUPLEX
 * ---------------
 * Full duplex on one ESP32-S3 needs two I2S peripherals running together plus
 * acoustic echo cancellation, because the microphone hears the speaker in a
 * doorbell-sized enclosure and feeds it straight back. AEC is a serious DSP
 * problem and Espressif's implementation is part of esp-adf, a much larger
 * dependency.
 *
 * Half duplex sidesteps it: only one direction is live at a time, so there is
 * nothing to cancel. It is how every walkie-talkie works and it is what a
 * doorbell actually needs — one person speaks, then the other.
 *
 * `setDirection()` switches. The switch is not instant: the driver is stopped
 * and restarted, which takes a few milliseconds, so do not switch per packet.
 * =============================================================================
 */

#ifndef INTERCOM_AUDIO_H
#define INTERCOM_AUDIO_H

#include <cstddef>
#include <cstdint>

#include "esp_err.h"

/** 16 kHz mono is plenty for speech and a quarter of the bandwidth of 44.1. */
#define AUDIO_SAMPLE_RATE 16000

/** Samples per chunk. 320 = 20 ms at 16 kHz, the usual voice frame. */
#define AUDIO_FRAME_SAMPLES 320

/** Which way audio is flowing. */
enum class AudioDirection : uint8_t {
    IDLE = 0,  ///< Neither; both peripherals stopped.
    LISTEN,    ///< Microphone live: the visitor is talking.
    TALK,      ///< Speaker live: the resident is talking.
};

class IntercomAudio {
public:
    IntercomAudio()                                = default;
    IntercomAudio(const IntercomAudio&)            = delete;
    IntercomAudio& operator=(const IntercomAudio&) = delete;

    /**
     * @brief Configure both I2S peripherals. Nothing runs until setDirection().
     *
     * @param mic_ws     INMP441 word select (LRCL)
     * @param mic_sck    INMP441 bit clock
     * @param mic_sd     INMP441 data out
     * @param spk_bclk   MAX98357A bit clock
     * @param spk_lrc    MAX98357A word select
     * @param spk_din    MAX98357A data in
     */
    esp_err_t init(int mic_ws, int mic_sck, int mic_sd, int spk_bclk, int spk_lrc, int spk_din);

    void deinit();
    bool isReady() const { return _ready; }

    /** @brief Switch direction. Stops the other side first. */
    esp_err_t setDirection(AudioDirection direction);
    AudioDirection direction() const { return _direction; }

    /**
     * @brief Read one frame of microphone audio.
     *
     * @param out      16-bit signed mono samples.
     * @param samples  Capacity of @p out in samples.
     * @param got      Samples actually read.
     * @return ESP_ERR_INVALID_STATE unless the direction is LISTEN.
     */
    esp_err_t read(int16_t* out, size_t samples, size_t* got);

    /**
     * @brief Play one frame of audio.
     * @return ESP_ERR_INVALID_STATE unless the direction is TALK.
     */
    esp_err_t write(const int16_t* samples, size_t count, size_t* written);

    /** @brief Playback volume, 0..100. Applied in software before the DAC. */
    void setVolume(uint8_t percent);
    uint8_t volume() const { return _volume; }

    /**
     * @brief Peak level of the last frame read, 0..100.
     *
     * Cheap "is anyone actually talking" signal, so the firmware can avoid
     * sending silence over the network.
     */
    uint8_t inputLevel() const { return _input_level; }

private:
    bool _ready               = false;
    AudioDirection _direction = AudioDirection::IDLE;
    uint8_t _volume           = 70;
    uint8_t _input_level      = 0;

    /* i2s_chan_handle_t, kept opaque so this header does not drag the driver
     * into everything that includes it. */
    void* _rx = nullptr;
    void* _tx = nullptr;
};

#endif /* INTERCOM_AUDIO_H */
