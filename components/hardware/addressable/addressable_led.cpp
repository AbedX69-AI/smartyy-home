/**
 * @file addressable_led.cpp
 * @brief Addressable LED strip driver implementation (ESP-IDF).
 *
 * @details
 * Implements RMT-based communication for WS2812B, SK6812 RGBW, and SK6812 RGBWW
 * addressable LED strips. Uses double buffering for flicker-free updates.
 */

/*
 * =============================================================================
 * BEGINNER'S GUIDE: HOW THIS IMPLEMENTATION WORKS
 * =============================================================================
 * 
 * THE MAIN FLOW:
 * 
 *     1. Constructor   → Store configuration (pin, numLeds, type)
 *     2. init()        → Allocate buffers, configure RMT peripheral
 *     3. setPixel()    → Write color data to back buffer
 *     4. show()        → Swap buffers, transmit front buffer via RMT
 * 
 * LEDs only change when you call show()!
 * 
 * =============================================================================
 * RMT PERIPHERAL OVERVIEW
 * =============================================================================
 * 
 * RMT = Remote Control Transceiver
 * 
 * Originally designed for IR remote control, but perfect for LED protocols
 * because it generates precise timing signals in hardware.
 * 
 * HOW RMT WORKS:
 * 
 *     1. You define "symbols" - each symbol is a HIGH duration + LOW duration
 *     2. RMT outputs these symbols one after another
 *     3. Timing is handled by hardware, not software
 *     4. CPU is free to do other things while RMT transmits
 * 
 * FOR WS2812B LEDS:
 * 
 *     Bit "0": 0.4µs HIGH, 0.85µs LOW
 *     Bit "1": 0.8µs HIGH, 0.45µs LOW
 *     Reset:   >50µs LOW
 * 
 *     We create an "encoder" that converts bytes → RMT symbols.
 * 
 * =============================================================================
 * TIMING DIAGRAM
 * =============================================================================
 * 
 *     One bit "0":
 *     ┌────┐
 *     │    │
 *     │    └─────────────
 *     │ T0H │    T0L    │
 *     │0.4µs│   0.85µs  │
 *     
 *     One bit "1":
 *     ┌──────────┐
 *     │          │
 *     │          └───────
 *     │   T1H    │  T1L  │
 *     │  0.8µs   │0.45µs │
 *     
 *     One byte (8 bits) sent MSB first:
 *     
 *     Byte 0xA5 = 1010_0101
 *     
 *     ┌────────┐┌───┐┌────────┐┌───┐┌───┐┌────────┐┌───┐┌────────┐
 *     │   1    ││ 0 ││   1    ││ 0 ││ 0 ││   1    ││ 0 ││   1    │
 *     └────────┘└───┘└────────┘└───┘└───┘└────────┘└───┘└────────┘
 *       long    short  long   short short  long   short  long
 *       HIGH    HIGH   HIGH   HIGH  HIGH   HIGH   HIGH   HIGH
 * 
 * =============================================================================
 */

#include "addressable_led.h"
#include <esp_log.h>
#include <esp_attr.h>           // IRAM_ATTR for RMT encoder callbacks
#include <freertos/FreeRTOS.h>  // pdMS_TO_TICKS
#include <freertos/task.h>
#include <cstring>  // For memset, memcpy
#include <cmath>    // For pow (gamma calculation)

/*
 * -----------------------------------------------------------------------------
 * LOGGING TAG
 * -----------------------------------------------------------------------------
 * 
 * This string appears in log messages to identify this module.
 * 
 * Example output:
 *     I (1234) AddressableLED: Initialized 60 LEDs on GPIO 4
 */
static const char* TAG = "AddressableLED";

/*
 * =============================================================================
 * TIMING CONSTANTS
 * =============================================================================
 * 
 * These define the pulse widths for the WS2812B/SK6812 protocol.
 * Times are in nanoseconds.
 * 
 * WS2812B SPECIFICATION:
 *     T0H: 220-380ns (we use 300ns, center of range)
 *     T0L: 580-1000ns (we use 900ns)
 *     T1H: 580-1000ns (we use 900ns)
 *     T1L: 220-420ns (we use 300ns)
 *     Reset: >280µs (we use 280µs)
 * 
 * SK6812 is compatible with same timing.
 * 
 * NOTE: These timings work for both WS2812B and SK6812 because they
 * use the same protocol. Only the data format (bytes per pixel) differs.
 */

// Timing in nanoseconds
static constexpr uint32_t WS2812_T0H_NS   = 300;  ///< Bit 0 HIGH time
static constexpr uint32_t WS2812_T0L_NS   = 900;  ///< Bit 0 LOW time
static constexpr uint32_t WS2812_T1H_NS   = 900;  ///< Bit 1 HIGH time
static constexpr uint32_t WS2812_T1L_NS   = 300;  ///< Bit 1 LOW time
static constexpr uint32_t WS2812_RESET_US = 280;  ///< Reset pulse (µs)

// RMT resolution (10MHz = 100ns per tick)
static constexpr uint32_t RMT_RESOLUTION_HZ = 10000000;

/*
 * =============================================================================
 * GAMMA CORRECTION TABLE
 * =============================================================================
 * 
 * Pre-calculated lookup table for gamma correction.
 * 
 * Formula: output = 255 * pow(input / 255, gamma)
 * 
 * With gamma = 2.2:
 *     Input 0   → Output 0
 *     Input 64  → Output 9
 *     Input 128 → Output 55
 *     Input 192 → Output 145
 *     Input 255 → Output 255
 * 
 * This makes brightness appear linear to human eyes.
 * Low values get even lower, high values stay similar.
 */
const uint8_t AddressableLED::GAMMA_TABLE[256] = {
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
        0,   0,   0,   0,   0,   0,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,
        2,   2,   2,   2,   2,   2,   2,   2,   3,   3,   3,   3,   3,   3,   4,   4,   4,   4,
        5,   5,   5,   5,   5,   6,   6,   6,   6,   7,   7,   7,   8,   8,   8,   9,   9,   9,
        10,  10,  10,  11,  11,  11,  12,  12,  13,  13,  13,  14,  14,  15,  15,  16,  16,  17,
        17,  18,  18,  19,  19,  20,  20,  21,  21,  22,  22,  23,  24,  24,  25,  25,  26,  27,
        27,  28,  29,  29,  30,  31,  31,  32,  33,  34,  34,  35,  36,  37,  37,  38,  39,  40,
        40,  41,  42,  43,  44,  45,  45,  46,  47,  48,  49,  50,  51,  52,  53,  54,  55,  55,
        56,  57,  58,  59,  60,  61,  62,  63,  65,  66,  67,  68,  69,  70,  71,  72,  73,  74,
        76,  77,  78,  79,  80,  82,  83,  84,  85,  87,  88,  89,  90,  92,  93,  94,  96,  97,
        99,  100, 101, 103, 104, 106, 107, 108, 110, 111, 113, 114, 116, 117, 119, 121, 122, 124,
        125, 127, 129, 130, 132, 134, 135, 137, 139, 140, 142, 144, 146, 147, 149, 151, 153, 155,
        156, 158, 160, 162, 164, 166, 168, 170, 172, 174, 176, 178, 180, 182, 184, 186, 188, 190,
        192, 194, 196, 199, 201, 203, 205, 207, 210, 212, 214, 216, 219, 221, 223, 226, 228, 231,
        233, 235, 238, 255};

/*
 * =============================================================================
 * LED STRIP ENCODER STRUCTURE
 * =============================================================================
 * 
 * This is a custom RMT encoder that converts byte data into RMT symbols.
 * 
 * RMT encoders are like translators:
 *     Input:  Byte array [0xFF, 0x00, 0x80, ...]
 *     Output: RMT symbols (timed pulses)
 * 
 * The encoder converts each byte, bit by bit, into the correct pulse widths.
 */

/**
 * @brief Custom encoder for LED strip data.
 *
 * @details
 * Combines a bytes encoder (for color data) with a copy encoder (for reset pulse).
 */
typedef struct {
    rmt_encoder_t base;            ///< Base encoder interface
    rmt_encoder_t* bytes_encoder;  ///< Encodes color bytes → RMT symbols
    rmt_encoder_t* copy_encoder;   ///< Encodes reset pulse
    rmt_symbol_word_t reset_code;  ///< Reset pulse symbol
    int state;                     ///< Encoder state machine
} led_strip_encoder_t;

/*
 * =============================================================================
 * ENCODER CALLBACK: ENCODE
 * =============================================================================
 * 
 * This function is called by RMT to encode data for transmission.
 * It's a callback - RMT calls it when it needs more data.
 * 
 * STATE MACHINE:
 *     State 0: Encode color bytes
 *     State 1: Encode reset pulse (signals end of frame)
 */
static size_t IRAM_ATTR led_strip_encode(rmt_encoder_t* encoder, rmt_channel_handle_t channel,
                                         const void* primary_data, size_t data_size,
                                         rmt_encode_state_t* ret_state) {
    led_strip_encoder_t* led_encoder = __containerof(encoder, led_strip_encoder_t, base);
    rmt_encode_state_t session_state = RMT_ENCODING_RESET;
    size_t encoded_symbols           = 0;

    switch (led_encoder->state) {
        case 0:  // Encode color bytes
            encoded_symbols += led_encoder->bytes_encoder->encode(
                    led_encoder->bytes_encoder, channel, primary_data, data_size, &session_state);

            if (session_state & RMT_ENCODING_COMPLETE) {
                led_encoder->state = 1;  // Move to reset pulse
            }
            if (session_state & RMT_ENCODING_MEM_FULL) {
                *ret_state = RMT_ENCODING_MEM_FULL;
                return encoded_symbols;
            }
            // Fall through to encode reset

        case 1:  // Encode reset pulse
            encoded_symbols += led_encoder->copy_encoder->encode(
                    led_encoder->copy_encoder, channel, &led_encoder->reset_code,
                    sizeof(led_encoder->reset_code), &session_state);

            if (session_state & RMT_ENCODING_COMPLETE) {
                led_encoder->state = 0;  // Reset for next frame
                *ret_state         = RMT_ENCODING_COMPLETE;
            }
            break;
    }

    return encoded_symbols;
}

/*
 * =============================================================================
 * ENCODER CALLBACK: RESET
 * =============================================================================
 * 
 * Resets the encoder state machine to initial state.
 * Called when starting a new transmission.
 */
static esp_err_t led_strip_encoder_reset(rmt_encoder_t* encoder) {
    led_strip_encoder_t* led_encoder = __containerof(encoder, led_strip_encoder_t, base);
    rmt_encoder_reset(led_encoder->bytes_encoder);
    rmt_encoder_reset(led_encoder->copy_encoder);
    led_encoder->state = 0;
    return ESP_OK;
}

/*
 * =============================================================================
 * ENCODER CALLBACK: DELETE
 * =============================================================================
 * 
 * Frees memory used by the encoder when it's no longer needed.
 */
static esp_err_t led_strip_encoder_delete(rmt_encoder_t* encoder) {
    led_strip_encoder_t* led_encoder = __containerof(encoder, led_strip_encoder_t, base);
    rmt_del_encoder(led_encoder->bytes_encoder);
    rmt_del_encoder(led_encoder->copy_encoder);
    delete led_encoder;
    return ESP_OK;
}

/*
 * =============================================================================
 * CONSTRUCTOR
 * =============================================================================
 */
AddressableLED::AddressableLED(gpio_num_t pin, uint16_t num_leds, LedType type, ColorOrder order)
    : _pin(pin),
      _num_leds(num_leds),
      _led_type(type),
      _color_order(order),
      _bytes_per_led(calcBytesPerLed(type)),
      _initialized(false),
      _brightness(255),      // Full brightness by default
      _gamma_enabled(true),  // Gamma ON by default
      _front_buffer(nullptr),
      _back_buffer(nullptr),
      _buffer_size(0),
      _rmt_channel(nullptr),
      _rmt_encoder(nullptr) {
    /*
     * Constructor just stores configuration.
     * Actual initialization happens in init().
     * 
     * We calculate bytesPerLed here so it's available immediately.
     * Buffer allocation is deferred to init().
     */

    // If no color order specified, use default for LED type
    if (order == ColorOrder::GRB) {
        _color_order = getDefaultOrder(type);
    }

    _buffer_size = _num_leds * _bytes_per_led;

    ESP_LOGI(TAG, "Created AddressableLED: %d LEDs, %d bytes/LED, buffer=%d bytes", num_leds,
             _bytes_per_led, _buffer_size);
}

/*
 * =============================================================================
 * DESTRUCTOR
 * =============================================================================
 */
AddressableLED::~AddressableLED() {
    /*
     * Clean up in reverse order of allocation:
     * 1. Delete encoder
     * 2. Delete RMT channel
     * 3. Free buffers
     */

    if (_rmt_encoder) {
        rmt_del_encoder(_rmt_encoder);
        _rmt_encoder = nullptr;
    }

    if (_rmt_channel) {
        rmt_disable(_rmt_channel);
        rmt_del_channel(_rmt_channel);
        _rmt_channel = nullptr;
    }

    if (_front_buffer) {
        delete[] _front_buffer;
        _front_buffer = nullptr;
    }

    if (_back_buffer) {
        delete[] _back_buffer;
        _back_buffer = nullptr;
    }

    ESP_LOGI(TAG, "AddressableLED destroyed");
}

/*
 * =============================================================================
 * INITIALIZATION
 * =============================================================================
 */
bool AddressableLED::init() {
    ESP_LOGI(TAG, "Initializing AddressableLED on GPIO %d", pin);

    /*
     * -------------------------------------------------------------------------
     * STEP 1: Allocate double buffers
     * -------------------------------------------------------------------------
     * 
     * We allocate TWO buffers of the same size:
     *     - frontBuffer: Currently being sent to LEDs
     *     - backBuffer:  Where setPixel() writes new data
     * 
     * new uint8_t[size] allocates 'size' bytes of memory.
     * We check for nullptr in case memory allocation fails.
     */
    _front_buffer = new uint8_t[_buffer_size];
    _back_buffer  = new uint8_t[_buffer_size];

    if (!_front_buffer || !_back_buffer) {
        ESP_LOGE(TAG, "Failed to allocate buffers (%d bytes each)", _buffer_size);
        return false;
    }

    // Initialize buffers to zero (all LEDs off)
    memset(_front_buffer, 0, _buffer_size);
    memset(_back_buffer, 0, _buffer_size);

    ESP_LOGI(TAG, "Allocated double buffers: %d bytes each", _buffer_size);

    /*
     * -------------------------------------------------------------------------
     * STEP 2: Configure RMT channel
     * -------------------------------------------------------------------------
     * 
     * RMT channel configuration:
     *     - resolution_hz: How fast the RMT timer ticks (10MHz = 100ns per tick)
     *     - gpio_num: Which pin outputs the data
     *     - mem_block_symbols: How many symbols fit in RMT memory (48 is default)
     *     - trans_queue_depth: How many pending transmissions (1 is fine)
     */
    rmt_tx_channel_config_t tx_config = {};
    tx_config.gpio_num                = _pin;
    tx_config.clk_src                 = RMT_CLK_SRC_DEFAULT;
    tx_config.resolution_hz           = RMT_RESOLUTION_HZ;
    tx_config.mem_block_symbols       = 48;
    tx_config.trans_queue_depth       = 1;
    tx_config.flags.invert_out        = false;
    tx_config.flags.with_dma          = false;  // DMA not needed for most strips

    esp_err_t err = rmt_new_tx_channel(&tx_config, &_rmt_channel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create RMT channel: %s", esp_err_to_name(err));
        return false;
    }

    ESP_LOGI(TAG, "RMT channel created");

    /*
     * -------------------------------------------------------------------------
     * STEP 3: Create LED strip encoder
     * -------------------------------------------------------------------------
     * 
     * The encoder converts byte data → RMT symbols.
     * We create a custom encoder that handles both color data and reset pulse.
     */
    if (!createEncoder()) {
        ESP_LOGE(TAG, "Failed to create encoder");
        rmt_del_channel(_rmt_channel);
        return false;
    }

    ESP_LOGI(TAG, "Encoder created");

    /*
     * -------------------------------------------------------------------------
     * STEP 4: Enable RMT channel
     * -------------------------------------------------------------------------
     */
    err = rmt_enable(_rmt_channel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to enable RMT: %s", esp_err_to_name(err));
        return false;
    }

    _initialized = true;
    ESP_LOGI(TAG, "AddressableLED initialized successfully");
    return true;
}

/*
 * =============================================================================
 * CREATE ENCODER
 * =============================================================================
 * 
 * Creates the custom RMT encoder for LED strip data.
 * 
 * The encoder has two parts:
 *     1. bytes_encoder: Converts color bytes to pulses
 *     2. copy_encoder:  Adds reset pulse at the end
 */
bool AddressableLED::createEncoder() {
    /*
     * Calculate symbol durations based on RMT resolution.
     * 
     * At 10MHz, each tick is 100ns.
     * T0H = 300ns = 3 ticks
     * T1H = 900ns = 9 ticks
     * etc.
     */
    uint32_t t0h_ticks = WS2812_T0H_NS * RMT_RESOLUTION_HZ / 1000000000;
    uint32_t t0l_ticks = WS2812_T0L_NS * RMT_RESOLUTION_HZ / 1000000000;
    uint32_t t1h_ticks = WS2812_T1H_NS * RMT_RESOLUTION_HZ / 1000000000;
    uint32_t t1l_ticks = WS2812_T1L_NS * RMT_RESOLUTION_HZ / 1000000000;

    /*
     * Allocate encoder structure.
     * We use 'new' instead of malloc for C++ compatibility.
     */
    led_strip_encoder_t* led_encoder = new led_strip_encoder_t();
    if (!led_encoder) {
        ESP_LOGE(TAG, "Failed to allocate encoder");
        return false;
    }

    /*
     * Set up encoder callbacks.
     * These are the functions RMT calls to encode data.
     */
    led_encoder->base.encode = led_strip_encode;
    led_encoder->base.reset  = led_strip_encoder_reset;
    led_encoder->base.del    = led_strip_encoder_delete;
    led_encoder->state       = 0;

    /*
     * Create bytes encoder.
     * This encodes each bit of input bytes as HIGH/LOW pulses.
     */
    rmt_bytes_encoder_config_t bytes_config = {};
    bytes_config.bit0.level0                = 1;  // HIGH first for bit 0
    bytes_config.bit0.duration0             = t0h_ticks;
    bytes_config.bit0.level1                = 0;  // Then LOW
    bytes_config.bit0.duration1             = t0l_ticks;
    bytes_config.bit1.level0                = 1;  // HIGH first for bit 1
    bytes_config.bit1.duration0             = t1h_ticks;
    bytes_config.bit1.level1                = 0;  // Then LOW
    bytes_config.bit1.duration1             = t1l_ticks;
    bytes_config.flags.msb_first            = true;  // Send MSB first (LED protocol requirement)

    esp_err_t err = rmt_new_bytes_encoder(&bytes_config, &led_encoder->bytes_encoder);
    if (err != ESP_OK) {
        delete led_encoder;
        return false;
    }

    /*
     * Create copy encoder for reset pulse.
     * The reset pulse is just a long LOW period.
     */
    rmt_copy_encoder_config_t copy_config = {};
    err = rmt_new_copy_encoder(&copy_config, &led_encoder->copy_encoder);
    if (err != ESP_OK) {
        rmt_del_encoder(led_encoder->bytes_encoder);
        delete led_encoder;
        return false;
    }

    /*
     * Configure reset code.
     * This is a symbol that's just LOW for the reset duration.
     */
    uint32_t reset_ticks              = WS2812_RESET_US * RMT_RESOLUTION_HZ / 1000000;
    led_encoder->reset_code.level0    = 0;
    led_encoder->reset_code.duration0 = reset_ticks / 2;
    led_encoder->reset_code.level1    = 0;
    led_encoder->reset_code.duration1 = reset_ticks / 2;

    _rmt_encoder = &led_encoder->base;
    return true;
}

/*
 * =============================================================================
 * HELPER: CALCULATE BYTES PER LED
 * =============================================================================
 */
uint8_t AddressableLED::calcBytesPerLed(LedType type) {
    switch (type) {
        case LedType::WS2812B:
            return 3;  // R, G, B
        case LedType::SK6812_RGBW:
            return 4;  // R, G, B, W
        case LedType::SK6812_RGBWW:
            return 5;  // R, G, B, WW, CW
        default:
            return 3;
    }
}

/*
 * =============================================================================
 * HELPER: GET DEFAULT COLOR ORDER
 * =============================================================================
 */
ColorOrder AddressableLED::getDefaultOrder(LedType type) {
    switch (type) {
        case LedType::WS2812B:
            return ColorOrder::GRB;
        case LedType::SK6812_RGBW:
            return ColorOrder::GRBW;
        case LedType::SK6812_RGBWW:
            return ColorOrder::GRBWW;
        default:
            return ColorOrder::GRB;
    }
}

/*
 * =============================================================================
 * HELPER: APPLY CORRECTIONS (BRIGHTNESS + GAMMA)
 * =============================================================================
 * 
 * Applies brightness scaling and gamma correction to a color value.
 * 
 * ORDER OF OPERATIONS:
 *     1. Gamma correction (if enabled)
 *     2. Brightness scaling
 * 
 * WHY THIS ORDER?
 * 
 * Gamma first because it's about perception.
 * Then brightness to scale the final output.
 */
uint8_t AddressableLED::applyCorrections(uint8_t value) const {
    // Apply gamma correction
    uint8_t corrected = _gamma_enabled ? GAMMA_TABLE[value] : value;

    // Apply brightness scaling
    // Use 16-bit math to avoid overflow: (255 * 255 = 65025, fits in uint16_t)
    return (uint8_t)(((uint16_t)corrected * _brightness) / 255);
}

/*
 * =============================================================================
 * HELPER: WRITE TO BUFFER
 * =============================================================================
 * 
 * Writes color data to the back buffer at the correct byte positions
 * based on the configured color order.
 * 
 * This function handles all the color order permutations so other
 * functions don't have to worry about it.
 */
void AddressableLED::writeToBuffer(uint16_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t w,
                                   uint8_t ww, uint8_t cw) {
    if (index >= num_leds) {
        return;  // Out of bounds, silently ignore
    }

    // Calculate byte offset in buffer
    size_t offset = index * _bytes_per_led;

    // Apply corrections to all values
    uint8_t cr  = applyCorrections(r);
    uint8_t cg  = applyCorrections(g);
    uint8_t cb  = applyCorrections(b);
    uint8_t cw1 = applyCorrections(w);
    uint8_t cww = applyCorrections(ww);
    uint8_t ccw = applyCorrections(cw);

    /*
     * Write bytes in the correct order based on colorOrder.
     * Each case assigns bytes 0, 1, 2, ... in the order specified.
     */
    switch (_color_order) {
        // 3-channel orders
        case ColorOrder::GRB:
            _back_buffer[offset + 0] = cg;
            _back_buffer[offset + 1] = cr;
            _back_buffer[offset + 2] = cb;
            break;

        case ColorOrder::RGB:
            _back_buffer[offset + 0] = cr;
            _back_buffer[offset + 1] = cg;
            _back_buffer[offset + 2] = cb;
            break;

        case ColorOrder::BGR:
            _back_buffer[offset + 0] = cb;
            _back_buffer[offset + 1] = cg;
            _back_buffer[offset + 2] = cr;
            break;

        case ColorOrder::BRG:
            _back_buffer[offset + 0] = cb;
            _back_buffer[offset + 1] = cr;
            _back_buffer[offset + 2] = cg;
            break;

        case ColorOrder::RBG:
            _back_buffer[offset + 0] = cr;
            _back_buffer[offset + 1] = cb;
            _back_buffer[offset + 2] = cg;
            break;

        case ColorOrder::GBR:
            _back_buffer[offset + 0] = cg;
            _back_buffer[offset + 1] = cb;
            _back_buffer[offset + 2] = cr;
            break;

        // 4-channel orders
        case ColorOrder::GRBW:
            _back_buffer[offset + 0] = cg;
            _back_buffer[offset + 1] = cr;
            _back_buffer[offset + 2] = cb;
            _back_buffer[offset + 3] = cw1;
            break;

        case ColorOrder::RGBW:
            _back_buffer[offset + 0] = cr;
            _back_buffer[offset + 1] = cg;
            _back_buffer[offset + 2] = cb;
            _back_buffer[offset + 3] = cw1;
            break;

        case ColorOrder::BGRW:
            _back_buffer[offset + 0] = cb;
            _back_buffer[offset + 1] = cg;
            _back_buffer[offset + 2] = cr;
            _back_buffer[offset + 3] = cw1;
            break;

        case ColorOrder::WGRB:
            _back_buffer[offset + 0] = cw1;
            _back_buffer[offset + 1] = cg;
            _back_buffer[offset + 2] = cr;
            _back_buffer[offset + 3] = cb;
            break;

        // 5-channel orders
        case ColorOrder::GRBWW:
            _back_buffer[offset + 0] = cg;
            _back_buffer[offset + 1] = cr;
            _back_buffer[offset + 2] = cb;
            _back_buffer[offset + 3] = cww;
            _back_buffer[offset + 4] = ccw;
            break;

        case ColorOrder::RGBWW:
            _back_buffer[offset + 0] = cr;
            _back_buffer[offset + 1] = cg;
            _back_buffer[offset + 2] = cb;
            _back_buffer[offset + 3] = cww;
            _back_buffer[offset + 4] = ccw;
            break;

        default:
            // Default to GRB
            _back_buffer[offset + 0] = cg;
            _back_buffer[offset + 1] = cr;
            _back_buffer[offset + 2] = cb;
            break;
    }
}

/*
 * =============================================================================
 * SET PIXEL - RGB VERSION (3 channels)
 * =============================================================================
 */
void AddressableLED::setPixel(uint16_t index, uint8_t r, uint8_t g, uint8_t b) {
    if (!_initialized) {
        ESP_LOGW(TAG, "setPixel called before init()");
        return;
    }

    writeToBuffer(index, r, g, b, 0, 0, 0);
}

/*
 * =============================================================================
 * SET PIXEL - RGBW VERSION (4 channels)
 * =============================================================================
 */
void AddressableLED::setPixel(uint16_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t w) {
    if (!_initialized) {
        ESP_LOGW(TAG, "setPixel called before init()");
        return;
    }

    // Warn if using RGBW on RGB strip
    if (_led_type == LedType::WS2812B) {
        ESP_LOGW(TAG, "setPixel(RGBW) called on WS2812B strip - W ignored");
        writeToBuffer(index, r, g, b, 0, 0, 0);
        return;
    }

    writeToBuffer(index, r, g, b, w, 0, 0);
}

/*
 * =============================================================================
 * SET PIXEL - RGBWW VERSION (5 channels)
 * =============================================================================
 */
void AddressableLED::setPixel(uint16_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t ww,
                              uint8_t cw) {
    if (!_initialized) {
        ESP_LOGW(TAG, "setPixel called before init()");
        return;
    }

    // Warn if using RGBWW on non-RGBWW strip
    if (_led_type == LedType::WS2812B) {
        ESP_LOGW(TAG, "setPixel(RGBWW) called on WS2812B - WW/CW ignored");
        writeToBuffer(index, r, g, b, 0, 0, 0);
        return;
    }

    if (_led_type == LedType::SK6812_RGBW) {
        ESP_LOGW(TAG, "setPixel(RGBWW) called on RGBW strip - CW ignored, WW used as W");
        writeToBuffer(index, r, g, b, ww, 0, 0);
        return;
    }

    writeToBuffer(index, r, g, b, 0, ww, cw);
}

/*
 * =============================================================================
 * FILL - ALL PIXELS SAME COLOR
 * =============================================================================
 */
void AddressableLED::fill(uint8_t r, uint8_t g, uint8_t b) {
    for (uint16_t i = 0; i < num_leds; i++) {
        setPixel(i, r, g, b);
    }
}

void AddressableLED::fill(uint8_t r, uint8_t g, uint8_t b, uint8_t w) {
    for (uint16_t i = 0; i < num_leds; i++) {
        setPixel(i, r, g, b, w);
    }
}

void AddressableLED::fill(uint8_t r, uint8_t g, uint8_t b, uint8_t ww, uint8_t cw) {
    for (uint16_t i = 0; i < num_leds; i++) {
        setPixel(i, r, g, b, ww, cw);
    }
}

/*
 * =============================================================================
 * CLEAR - ALL PIXELS OFF
 * =============================================================================
 */
void AddressableLED::clear() {
    if (!_initialized)
        return;

    // Faster than calling setPixel for each LED
    memset(_back_buffer, 0, _buffer_size);
}

/*
 * =============================================================================
 * BRIGHTNESS CONTROL
 * =============================================================================
 */
void AddressableLED::setBrightness(uint8_t newBrightness) {
    _brightness = newBrightness;
}

uint8_t AddressableLED::getBrightness() const {
    return _brightness;
}

/*
 * =============================================================================
 * GAMMA CORRECTION CONTROL
 * =============================================================================
 */
void AddressableLED::setGammaCorrection(bool enable) {
    _gamma_enabled = enable;
}

bool AddressableLED::isGammaCorrectionEnabled() const {
    return _gamma_enabled;
}

/*
 * =============================================================================
 * SHOW - SEND DATA TO LED STRIP
 * =============================================================================
 * 
 * This is where the magic happens!
 * 
 * STEPS:
 *     1. Swap front and back buffers
 *     2. Start RMT transmission of front buffer
 *     3. Wait for transmission to complete (blocking)
 * 
 * WHY WAIT?
 * 
 * We wait because:
 *     - Ensures LEDs are updated before returning
 *     - Prevents buffer overwrite issues
 *     - Simplifies usage (no need for callbacks)
 * 
 * For non-blocking, you'd use rmt_transmit() without wait, but that
 * requires more complex state management.
 */
void AddressableLED::show() {
    if (!_initialized) {
        ESP_LOGW(TAG, "show() called before init()");
        return;
    }

    /*
     * -------------------------------------------------------------------------
     * STEP 1: Swap buffers
     * -------------------------------------------------------------------------
     * 
     * The back buffer (where we've been drawing) becomes the front buffer.
     * The old front buffer becomes the new back buffer.
     * 
     * This is just swapping pointers - very fast, no data copy.
     */
    uint8_t* temp = _front_buffer;
    _front_buffer = _back_buffer;
    _back_buffer  = temp;

    /*
     * -------------------------------------------------------------------------
     * STEP 2: Transmit front buffer via RMT
     * -------------------------------------------------------------------------
     * 
     * rmt_transmit() sends the data.
     * rmt_tx_wait_all_done() waits for completion.
     */
    rmt_transmit_config_t tx_config = {};
    tx_config.loop_count            = 0;  // No looping

    esp_err_t err =
            rmt_transmit(_rmt_channel, _rmt_encoder, _front_buffer, _buffer_size, &tx_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "RMT transmit failed: %s", esp_err_to_name(err));
        return;
    }

    // Wait for transmission to complete
    err = rmt_tx_wait_all_done(_rmt_channel, pdMS_TO_TICKS(1000));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "RMT wait failed: %s", esp_err_to_name(err));
    }
}

/*
 * =============================================================================
 * UTILITY METHODS
 * =============================================================================
 */
uint16_t AddressableLED::getNumLeds() const {
    return _num_leds;
}

LedType AddressableLED::getLedType() const {
    return _led_type;
}

uint8_t AddressableLED::getBytesPerLed() const {
    return _bytes_per_led;
}
