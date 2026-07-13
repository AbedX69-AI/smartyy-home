/**
 * @file addressable_led.h
 * @brief Addressable LED strip driver for ESP32 (ESP-IDF).
 *
 * @details
 * This component controls addressable LED strips like WS2812B, SK6812 RGBW,
 * and SK6812 RGBWW. Each LED in the strip can be set to a different color
 * independently. Uses the RMT (Remote Control) peripheral for precise timing.
 *
 * @note
 * Electrical assumptions:
 * - Data pin connected to strip's DIN (Data In)
 * - Common ground between ESP32 and LED strip
 * - External 5V power supply for strips (don't power from ESP32)
 *
 * @warning
 * Long strips draw significant current. 60 LEDs at full white = ~3.6A.
 * Always use appropriately rated power supplies.
 *
 * @par Supported LED Types
 * - WS2812B (RGB, 3 bytes per LED)
 * - SK6812 RGBW (RGB + White, 4 bytes per LED)
 * - SK6812 RGBWW (RGB + Warm White + Cool White, 5 bytes per LED)
 *
 * @par Tested boards
 * - ESP32D (original ESP32)
 * - ESP32-S3 WROOM
 * - ESP32-S3 Seeed XIAO
 * - ESP32-C6 WROOM
 * - ESP32-C6 Seeed XIAO
 */

/*
 * =============================================================================
 * BEGINNER'S GUIDE: ADDRESSABLE LED STRIPS
 * =============================================================================
 * 
 * If you're new to addressable LEDs, this section explains everything
 * from the ground up. Experienced developers can skip to the class definition.
 * 
 * =============================================================================
 * WHAT ARE ADDRESSABLE LEDS?
 * =============================================================================
 * 
 * Unlike regular LED strips where all LEDs are the same color, addressable
 * strips let you control EACH LED individually. You can make rainbows,
 * chase effects, or display patterns.
 * 
 * Physical appearance:
 * 
 *     ┌─────┐   ┌─────┐   ┌─────┐   ┌─────┐
 *     │ LED │───│ LED │───│ LED │───│ LED │───→ ...
 *     │  0  │   │  1  │   │  2  │   │  3  │
 *     └─────┘   └─────┘   └─────┘   └─────┘
 *        │         │         │         │
 *        └─────────┴─────────┴─────────┘
 *                      │
 *                  Data flows
 *                  this way →
 * 
 * Each LED has a tiny chip inside that:
 *     1. Reads incoming color data
 *     2. Keeps the first color for itself
 *     3. Passes remaining colors to the next LED
 * 
 * =============================================================================
 * HOW THE DATA PROTOCOL WORKS
 * =============================================================================
 * 
 * The ESP32 sends color data as a series of precisely-timed pulses:
 * 
 *     Bit "0":                 Bit "1":
 *     
 *     ┌──┐                     ┌────────┐
 *     │  │                     │        │
 *     │  └────────             │        └──
 *     
 *     ~0.4µs HIGH              ~0.8µs HIGH
 *     ~0.85µs LOW              ~0.45µs LOW
 * 
 * The timing must be VERY precise (within ~150 nanoseconds).
 * That's why we use the RMT peripheral - it handles timing in hardware.
 * 
 * DATA FORMAT (WS2812B example - 3 bytes per LED):
 * 
 *     For 3 LEDs with colors (R,G,B):
 *         LED 0: Red=255, Green=0, Blue=0
 *         LED 1: Red=0, Green=255, Blue=0
 *         LED 2: Red=0, Green=0, Blue=255
 *     
 *     Data sent (in GRB order, MSB first):
 *         [G0][R0][B0] [G1][R1][B1] [G2][R2][B2]
 *         [00][FF][00] [FF][00][00] [00][00][FF]
 *     
 *     After ~50µs of LOW (reset), LEDs display the colors.
 * 
 * =============================================================================
 * LED TYPES AND BYTES PER PIXEL
 * =============================================================================
 * 
 *     | Type         | Channels      | Bytes/LED | Common Use           |
 *     |--------------|---------------|-----------|----------------------|
 *     | WS2812B      | R, G, B       | 3         | Effects, accents     |
 *     | SK6812 RGBW  | R, G, B, W    | 4         | Room lighting        |
 *     | SK6812 RGBWW | R, G, B, WW, CW| 5        | Pro room lighting    |
 *     
 *     W  = White (dedicated white LED, better quality than RGB white)
 *     WW = Warm White (yellowish, ~2700K, cozy)
 *     CW = Cool White (bluish, ~6500K, clinical)
 * 
 * =============================================================================
 * COLOR ORDER - WHY IT MATTERS
 * =============================================================================
 * 
 * Different LED chips expect colors in different orders:
 * 
 *     WS2812B:  Usually GRB (Green, Red, Blue)
 *     SK6812:   Usually GRB or GRBW
 *     Others:   RGB, BGR, etc.
 * 
 * If your colors look wrong (red shows as green, etc.), you probably
 * have the wrong color order setting.
 * 
 * =============================================================================
 * GAMMA CORRECTION - WHY COLORS LOOK WRONG WITHOUT IT
 * =============================================================================
 * 
 * Human eyes don't perceive brightness linearly:
 * 
 *     PWM Value:    0%    25%    50%    75%   100%
 *     What you'd
 *     expect:       ○     ◔     ◑     ◕     ●
 *     
 *     What eyes
 *     actually
 *     see:          ○     ◕     ●     ●     ●
 *                         ↑
 *                    Already looks almost full!
 * 
 * 50% PWM looks much brighter than "half brightness" to our eyes.
 * 
 * GAMMA CORRECTION compensates for this:
 *     - Maps input values through a curve
 *     - Low values get even lower
 *     - Makes brightness appear linear to human eyes
 *     - Fades look smooth instead of jumpy
 * 
 * Typical gamma value: 2.2 or 2.8
 * 
 *     Input:   0   32   64   96  128  160  192  224  255
 *     Output:  0    1    5   15   32   60  100  158  255  (gamma 2.2)
 * 
 * =============================================================================
 * DOUBLE BUFFERING - WHY WE USE TWO BUFFERS
 * =============================================================================
 * 
 * SINGLE BUFFER PROBLEM:
 * 
 *     You're drawing LED 30 while RMT is sending LED 30.
 *     Result: Torn frame, some LEDs show old color, some show new.
 *     
 *         Buffer: [====SENDING====][DRAWING]
 *                          ↑           ↑
 *                    RMT reads    You write
 *                    old data     new data
 *                          ↓
 *                       CONFLICT!
 * 
 * DOUBLE BUFFER SOLUTION:
 * 
 *     Two separate buffers:
 *         - Front buffer: RMT is sending this (read-only)
 *         - Back buffer: You draw to this (write-only)
 *     
 *     When you call show():
 *         1. Wait for RMT to finish sending front buffer
 *         2. Swap the buffers
 *         3. Start sending the new front buffer
 *         4. You can immediately start drawing to new back buffer
 *     
 *         Before show():
 *             Front: [OLD FRAME - SENDING]
 *             Back:  [NEW FRAME - DRAWING]
 *         
 *         After show():
 *             Front: [NEW FRAME - SENDING]  (was back)
 *             Back:  [OLD FRAME - READY]    (was front)
 * 
 *     No conflicts, no tearing!
 * 
 * =============================================================================
 * WIRING DIAGRAM
 * =============================================================================
 * 
 *     ESP32                      LED Strip
 *     ─────                      ─────────
 *                                
 *     GPIO (any) ──────────────→ DIN (Data In)
 *                                
 *     GND ──────────┬──────────→ GND
 *                   │
 *                   │            5V Power Supply
 *                   │            ────────────────
 *                   │
 *                   └──────────→ GND (common ground!)
 *                                
 *                    ┌─────────→ VCC (+5V)
 *                    │
 *              [5V PSU]
 * 
 * IMPORTANT:
 *     - ESP32 GND must connect to both strip GND and PSU GND
 *     - Don't power strip from ESP32's 5V pin (not enough current)
 *     - Data wire should be short, or use a level shifter for long runs
 * 
 * =============================================================================
 * USAGE EXAMPLE
 * =============================================================================
 * 
 *     #include "addressable_led.h"
 *     
 *     void app_main(void) {
 *         // Create strip: 60 WS2812B LEDs on GPIO 4
 *         AddressableLED strip(GPIO_NUM_4, 60, LedType::WS2812B);
 *         
 *         // Initialize hardware
 *         strip.init();
 *         
 *         // Set brightness (optional, default is 255)
 *         strip.setBrightness(128);  // 50% brightness
 *         
 *         // Set some pixels
 *         strip.setPixel(0, 255, 0, 0);    // LED 0 = Red
 *         strip.setPixel(1, 0, 255, 0);    // LED 1 = Green
 *         strip.setPixel(2, 0, 0, 255);    // LED 2 = Blue
 *         
 *         // Send to strip (nothing visible until you call this!)
 *         strip.show();
 *         
 *         // Animation loop
 *         while (1) {
 *             // ... modify pixels ...
 *             strip.show();
 *             vTaskDelay(pdMS_TO_TICKS(16));  // ~60 FPS
 *         }
 *     }
 * 
 * =============================================================================
 */

#pragma once

/*
 * -----------------------------------------------------------------------------
 * INCLUDES
 * -----------------------------------------------------------------------------
 * 
 * What each header provides:
 * 
 * <driver/rmt_tx.h>
 *     ESP-IDF RMT (Remote Control Transceiver) transmit functions.
 *     We use RMT to generate the precise timing needed for LED data.
 *     
 * <driver/rmt_encoder.h>
 *     RMT encoder interface - converts our byte data into RMT symbols
 *     (timed HIGH/LOW pulses).
 * 
 * <driver/gpio.h>
 *     GPIO functions and gpio_num_t type for pin numbers.
 * 
 * <stdint.h>
 *     Fixed-width integer types: uint8_t, uint16_t, uint32_t, etc.
 *     These guarantee exact sizes across different platforms.
 * 
 * <stdbool.h>
 *     Boolean type (bool, true, false) for C compatibility.
 */
#include <driver/rmt_tx.h>
#include <driver/rmt_encoder.h>
#include <driver/gpio.h>
#include <stdint.h>
#include <stdbool.h>


/*
 * =============================================================================
 * LED TYPE ENUMERATION
 * =============================================================================
 * 
 * WHAT IS AN ENUM CLASS?
 * 
 * An "enum class" (also called "scoped enum") is a type-safe list of options.
 * It's like a multiple-choice question where you can only pick valid answers.
 * 
 *     // Old C-style enum (less safe):
 *     enum Color { RED, GREEN, BLUE };
 *     int x = RED;  // Works, but RED is just 0 - easy to mix up
 *     
 *     // Modern C++ enum class (safer):
 *     enum class Color { RED, GREEN, BLUE };
 *     Color c = Color::RED;  // Must use Color:: prefix
 *     int x = Color::RED;    // ERROR! Can't accidentally convert to int
 * 
 * WHY USE ENUM CLASS HERE?
 * 
 * Instead of remembering magic numbers like:
 *     strip.init(1);  // What does 1 mean? WS2812? SK6812?
 * 
 * You write clear, self-documenting code:
 *     strip.init(LedType::WS2812B);  // Obviously WS2812B!
 * 
 * The compiler also catches mistakes:
 *     strip.init(LedType::BANANA);  // ERROR! BANANA doesn't exist
 */

/**
 * @enum LedType
 * @brief Supported addressable LED chip types.
 *
 * @details
 * Each type has different bytes-per-pixel and default color ordering.
 * The driver automatically configures timing and buffer sizes based on type.
 */
enum class LedType {
    /**
     * @brief WS2812B - RGB LED (3 bytes per pixel)
     * 
     * Most common addressable LED. Default color order: GRB.
     * Good for effects and accents, but RGB-mixed white isn't great.
     */
    WS2812B,
    
    /**
     * @brief SK6812 RGBW - RGB + White LED (4 bytes per pixel)
     * 
     * Has dedicated white LED for better white quality.
     * Default color order: GRBW.
     * Good for room lighting where you want both colors and clean white.
     */
    SK6812_RGBW,
    
    /**
     * @brief SK6812 RGBWW - RGB + Warm White + Cool White (5 bytes per pixel)
     * 
     * Has both warm and cool white LEDs for color temperature control.
     * Default color order: GRBWW.
     * Best for professional room lighting with tunable white.
     */
    SK6812_RGBWW
};


/*
 * =============================================================================
 * COLOR ORDER ENUMERATION
 * =============================================================================
 * 
 * WHY DOES COLOR ORDER MATTER?
 * 
 * When you say "Red = 255", the LED needs to know which of its internal
 * LEDs to light up. Different manufacturers wire them differently:
 * 
 *     Your code: setPixel(i, 255, 0, 0)  // You want RED
 *     
 *     WS2812B (GRB order):
 *         Byte 0 = Green = 0
 *         Byte 1 = Red   = 255  ← RED lights up! Correct!
 *         Byte 2 = Blue  = 0
 *     
 *     Some clone LED (RGB order):
 *         Byte 0 = Red   = 0    ← Oops, Red is 0!
 *         Byte 1 = Green = 255  ← GREEN lights up! Wrong!
 *         Byte 2 = Blue  = 0
 * 
 * If colors look wrong, try a different ColorOrder setting.
 */

/**
 * @enum ColorOrder
 * @brief Byte ordering for color data sent to LEDs.
 *
 * @details
 * Most WS2812B use GRB. Most SK6812 use GRBW.
 * If your colors look wrong (red shows as green, etc.), try other orders.
 */
enum class ColorOrder {
    // 3-channel orders (for WS2812B and similar)
    GRB,    ///< Green, Red, Blue (WS2812B default)
    RGB,    ///< Red, Green, Blue
    BGR,    ///< Blue, Green, Red
    BRG,    ///< Blue, Red, Green
    RBG,    ///< Red, Blue, Green
    GBR,    ///< Green, Blue, Red
    
    // 4-channel orders (for SK6812 RGBW)
    GRBW,   ///< Green, Red, Blue, White (SK6812 RGBW default)
    RGBW,   ///< Red, Green, Blue, White
    BGRW,   ///< Blue, Green, Red, White
    WGRB,   ///< White, Green, Red, Blue
    
    // 5-channel orders (for SK6812 RGBWW)
    GRBWW,  ///< Green, Red, Blue, Warm White, Cool White (default)
    RGBWW   ///< Red, Green, Blue, Warm White, Cool White
};


/*
 * =============================================================================
 * ADDRESSABLE LED CLASS
 * =============================================================================
 * 
 * This is the main class you'll use. It handles:
 *     - Buffer management (double buffering)
 *     - Color ordering and gamma correction
 *     - RMT peripheral setup and data transmission
 *     - Brightness scaling
 */

/**
 * @class AddressableLED
 * @brief Driver for WS2812B, SK6812, and similar addressable LED strips.
 *
 * @details
 * Uses the RMT peripheral for precise timing. Supports double buffering
 * to prevent tearing. Includes optional gamma correction for better
 * perceived brightness linearity.
 *
 * Basic usage:
 * @code
 *     AddressableLED strip(GPIO_NUM_4, 60, LedType::WS2812B);
 *     strip.init();
 *     strip.setPixel(0, 255, 0, 0);  // Red
 *     strip.show();
 * @endcode
 */
class AddressableLED {

/*
 * =============================================================================
 * PUBLIC SECTION
 * =============================================================================
 * 
 * These are the functions and data that USERS of the class can access.
 * This is the "interface" - how you interact with the LED strip.
 */
public:

    /*
     * -------------------------------------------------------------------------
     * CONSTRUCTOR
     * -------------------------------------------------------------------------
     * 
     * The constructor stores configuration but does NOT initialize hardware.
     * You must call init() separately.
     * 
     * WHY SEPARATE init()?
     * 
     * This pattern allows:
     *     1. Creating the object early (maybe as a global)
     *     2. Initializing hardware when YOU decide (after other setup)
     *     3. Checking if initialization succeeded (init returns bool)
     * 
     * PARAMETERS EXPLAINED:
     * 
     *     pin:    Which GPIO pin connects to strip's DIN
     *     numLeds: How many LEDs in the strip (affects buffer size)
     *     type:   LED chip type (determines bytes per pixel)
     *     order:  Color byte order (if colors look wrong, change this)
     * 
     * DEFAULT VALUES:
     * 
     *     type = LedType::WS2812B     (most common)
     *     order = ColorOrder::GRB     (WS2812B default)
     * 
     * So for a simple WS2812B strip, you can just write:
     *     AddressableLED strip(GPIO_NUM_4, 60);
     */
    
    /**
     * @brief Construct an AddressableLED controller.
     *
     * @param pin      GPIO pin connected to strip's DIN (Data In).
     * @param numLeds  Number of LEDs in the strip.
     * @param type     LED chip type (default: WS2812B).
     * @param order    Color byte order (default: GRB for WS2812B).
     *
     * @note Does not initialize hardware. Call init() after construction.
     */
    AddressableLED(gpio_num_t pin, uint16_t numLeds,
                   LedType type = LedType::WS2812B,
                   ColorOrder order = ColorOrder::GRB);


    /*
     * -------------------------------------------------------------------------
     * DESTRUCTOR
     * -------------------------------------------------------------------------
     * 
     * Cleans up when the object is destroyed:
     *     - Frees buffer memory
     *     - Releases RMT channel
     *     - Resets GPIO to default state
     * 
     * WHY IS THIS IMPORTANT?
     * 
     * If we allocate memory (new/malloc) and don't free it, we get a
     * "memory leak" - the memory is wasted until the device reboots.
     * 
     * If we hold RMT channels and don't release them, other code can't
     * use those channels.
     */
    
    /**
     * @brief Destructor. Frees buffers and releases RMT resources.
     */
    ~AddressableLED();


    /*
     * -------------------------------------------------------------------------
     * INITIALIZATION
     * -------------------------------------------------------------------------
     * 
     * This function sets up all hardware and allocates memory:
     *     1. Allocate front and back buffers
     *     2. Configure RMT channel
     *     3. Create LED strip encoder
     *     4. Initialize gamma table (if enabled)
     * 
     * RETURNS:
     *     true  = Success, ready to use
     *     false = Failed (check logs for reason)
     * 
     * MUST BE CALLED before any other functions work correctly!
     */
    
    /**
     * @brief Initialize RMT peripheral and allocate buffers.
     *
     * @return true on success, false on failure (check logs).
     *
     * @warning Must be called before using any other methods.
     */
    bool init();


    /*
     * =========================================================================
     * PIXEL SETTING METHODS
     * =========================================================================
     * 
     * Three overloads for different LED types:
     *     setPixel(index, r, g, b)           - For WS2812B (RGB)
     *     setPixel(index, r, g, b, w)        - For SK6812 RGBW
     *     setPixel(index, r, g, b, ww, cw)   - For SK6812 RGBWW
     * 
     * WHAT IS AN OVERLOAD?
     * 
     * Multiple functions with the same name but different parameters.
     * The compiler picks the right one based on what you pass.
     * 
     *     setPixel(0, 255, 0, 0);           // 3 colors → RGB version
     *     setPixel(0, 255, 0, 0, 128);      // 4 colors → RGBW version
     *     setPixel(0, 255, 0, 0, 64, 64);   // 5 colors → RGBWW version
     * 
     * BOUNDS CHECKING:
     * 
     * If index >= numLeds, the function does nothing (no crash).
     * 
     * TYPE MISMATCH WARNING:
     * 
     * If you call setPixel(i, r, g, b, w) on a WS2812B strip (RGB only),
     * the driver will log a warning and ignore the W value.
     * This won't crash, but your code is probably wrong.
     */

    /**
     * @brief Set a pixel color (RGB version for WS2812B).
     *
     * @param index LED index (0 to numLeds-1).
     * @param r     Red component (0-255).
     * @param g     Green component (0-255).
     * @param b     Blue component (0-255).
     *
     * @note Out-of-bounds index is silently ignored.
     * @note Values are gamma-corrected if gamma is enabled.
     */
    void setPixel(uint16_t index, uint8_t r, uint8_t g, uint8_t b);


    /**
     * @brief Set a pixel color (RGBW version for SK6812 RGBW).
     *
     * @param index LED index (0 to numLeds-1).
     * @param r     Red component (0-255).
     * @param g     Green component (0-255).
     * @param b     Blue component (0-255).
     * @param w     White component (0-255).
     *
     * @note If used on WS2812B, logs warning and ignores W.
     */
    void setPixel(uint16_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t w);


    /**
     * @brief Set a pixel color (RGBWW version for SK6812 RGBWW).
     *
     * @param index LED index (0 to numLeds-1).
     * @param r     Red component (0-255).
     * @param g     Green component (0-255).
     * @param b     Blue component (0-255).
     * @param ww    Warm white component (0-255).
     * @param cw    Cool white component (0-255).
     *
     * @note If used on WS2812B or SK6812 RGBW, logs warning and ignores extra channels.
     */
    void setPixel(uint16_t index, uint8_t r, uint8_t g, uint8_t b,
                  uint8_t ww, uint8_t cw);


    /*
     * =========================================================================
     * BULK OPERATIONS
     * =========================================================================
     * 
     * fill():  Set ALL pixels to the same color
     * clear(): Turn off ALL pixels (set to black/off)
     * 
     * These are faster than calling setPixel() in a loop because
     * they're optimized for bulk operations.
     */

    /**
     * @brief Fill all pixels with the same RGB color.
     *
     * @param r Red component (0-255).
     * @param g Green component (0-255).
     * @param b Blue component (0-255).
     *
     * @note For RGBW/RGBWW strips, white channels are set to 0.
     */
    void fill(uint8_t r, uint8_t g, uint8_t b);


    /**
     * @brief Fill all pixels with RGBW color (for SK6812 RGBW).
     *
     * @param r Red component (0-255).
     * @param g Green component (0-255).
     * @param b Blue component (0-255).
     * @param w White component (0-255).
     */
    void fill(uint8_t r, uint8_t g, uint8_t b, uint8_t w);


    /**
     * @brief Fill all pixels with RGBWW color (for SK6812 RGBWW).
     *
     * @param r  Red component (0-255).
     * @param g  Green component (0-255).
     * @param b  Blue component (0-255).
     * @param ww Warm white component (0-255).
     * @param cw Cool white component (0-255).
     */
    void fill(uint8_t r, uint8_t g, uint8_t b, uint8_t ww, uint8_t cw);


    /**
     * @brief Turn off all pixels (set to black).
     *
     * @note Equivalent to fill(0, 0, 0) but slightly faster.
     */
    void clear();


    /*
     * =========================================================================
     * BRIGHTNESS CONTROL
     * =========================================================================
     * 
     * Global brightness scaling from 0 (off) to 255 (full).
     * 
     * HOW IT WORKS:
     * 
     *     When you set a pixel to (255, 0, 0) with brightness 128:
     *         Actual value sent = 255 * 128 / 255 = 128
     *     
     *     So 50% brightness means all values are halved.
     * 
     * WHY USE THIS?
     * 
     *     1. Limit power consumption (LEDs draw less at lower brightness)
     *     2. Reduce eye strain
     *     3. Fade effects (animate brightness for smooth fades)
     *     4. Match ambient lighting
     * 
     * WHEN IS BRIGHTNESS APPLIED?
     * 
     *     During setPixel() and fill(), before writing to buffer.
     *     So if you change brightness, you need to call setPixel() again
     *     for existing pixels to update.
     * 
     * ALTERNATIVE APPROACH:
     * 
     *     Instead of using global brightness, you could scale your colors
     *     manually. But global brightness is more convenient for most uses.
     */

    /**
     * @brief Set global brightness.
     *
     * @param brightness 0 (off) to 255 (full brightness).
     *
     * @note Already-set pixels won't change until you call setPixel() again.
     */
    void setBrightness(uint8_t brightness);


    /**
     * @brief Get current brightness setting.
     *
     * @return Current brightness (0-255).
     */
    uint8_t getBrightness() const;


    /*
     * =========================================================================
     * GAMMA CORRECTION CONTROL
     * =========================================================================
     * 
     * Gamma correction makes brightness look linear to human eyes.
     * Enabled by default. Disable if you need raw PWM values.
     */

    /**
     * @brief Enable or disable gamma correction.
     *
     * @param enable true to enable, false to disable.
     *
     * @note Gamma is enabled by default for better visual appearance.
     */
    void setGammaCorrection(bool enable);


    /**
     * @brief Check if gamma correction is enabled.
     *
     * @return true if gamma correction is enabled.
     */
    bool isGammaCorrectionEnabled() const;


    /*
     * =========================================================================
     * SHOW - SEND DATA TO STRIP
     * =========================================================================
     * 
     * This is the most important function after setPixel()!
     * 
     * NOTHING IS VISIBLE UNTIL YOU CALL show()!
     * 
     * setPixel() just writes to the back buffer (invisible).
     * show() swaps buffers and transmits to the LEDs.
     * 
     * TYPICAL PATTERN:
     * 
     *     // Setup phase
     *     strip.setPixel(0, ...);
     *     strip.setPixel(1, ...);
     *     strip.setPixel(2, ...);
     *     
     *     // Make it visible
     *     strip.show();  // NOW the LEDs light up!
     * 
     * WHAT HAPPENS INSIDE:
     * 
     *     1. Wait for previous transmission to complete (if any)
     *     2. Swap front and back buffers
     *     3. Start RMT transmission of front buffer
     *     4. Return immediately (transmission continues in background)
     * 
     * Because transmission continues in background, you can start
     * drawing the next frame immediately after show() returns.
     */

    /**
     * @brief Send buffer data to the LED strip.
     *
     * @note Blocks briefly if previous show() is still transmitting.
     * @note Transmission continues in background after returning.
     */
    void show();


    /*
     * =========================================================================
     * UTILITY METHODS
     * =========================================================================
     */

    /**
     * @brief Get the number of LEDs in the strip.
     *
     * @return Number of LEDs.
     */
    uint16_t getNumLeds() const;


    /**
     * @brief Get the LED type.
     *
     * @return LedType enum value.
     */
    LedType getLedType() const;


    /**
     * @brief Get bytes per LED for current type.
     *
     * @return 3 for WS2812B, 4 for SK6812 RGBW, 5 for SK6812 RGBWW.
     */
    uint8_t getBytesPerLed() const;


/*
 * =============================================================================
 * PRIVATE SECTION
 * =============================================================================
 * 
 * Internal implementation details. Users don't need to access these.
 */
private:

    /*
     * -------------------------------------------------------------------------
     * CONFIGURATION (set by constructor)
     * -------------------------------------------------------------------------
     */
    gpio_num_t pin;         ///< GPIO pin for data output
    uint16_t numLeds;       ///< Number of LEDs in strip
    LedType ledType;        ///< LED chip type
    ColorOrder colorOrder;  ///< Byte order for color data
    uint8_t bytesPerLed;    ///< Bytes per pixel (3, 4, or 5)


    /*
     * -------------------------------------------------------------------------
     * STATE
     * -------------------------------------------------------------------------
     */
    bool initialized;       ///< Has init() been called successfully?
    uint8_t brightness;     ///< Global brightness (0-255)
    bool gammaEnabled;      ///< Is gamma correction enabled?


    /*
     * -------------------------------------------------------------------------
     * DOUBLE BUFFER
     * -------------------------------------------------------------------------
     * 
     * Two buffers for flicker-free updates:
     *     - backBuffer: Where setPixel() writes (you draw here)
     *     - frontBuffer: What RMT is sending (being transmitted)
     * 
     * show() swaps these pointers.
     * 
     * bufferSize = numLeds * bytesPerLed
     */
    uint8_t* frontBuffer;   ///< Buffer being transmitted
    uint8_t* backBuffer;    ///< Buffer being drawn to
    size_t bufferSize;      ///< Size of each buffer in bytes


    /*
     * -------------------------------------------------------------------------
     * RMT PERIPHERAL
     * -------------------------------------------------------------------------
     * 
     * RMT (Remote Control Transceiver) is an ESP32 peripheral designed
     * for generating precise timing signals. Perfect for LED protocols.
     * 
     * rmtChannel: The RMT channel handle (ESP32 has multiple channels)
     * rmtEncoder: Converts our byte data into RMT symbols (timed pulses)
     */
    rmt_channel_handle_t rmtChannel;    ///< RMT TX channel handle
    rmt_encoder_handle_t rmtEncoder;    ///< Byte-to-RMT encoder


    /*
     * -------------------------------------------------------------------------
     * GAMMA TABLE
     * -------------------------------------------------------------------------
     * 
     * Pre-calculated lookup table for gamma correction.
     * Input (0-255) → Output (0-255, gamma-corrected)
     * 
     * Using a table is faster than calculating pow() each time.
     * 
     * 'static' means one copy shared by all instances.
     * 'constexpr' means it's calculated at compile time.
     */
    static constexpr float GAMMA_VALUE = 2.2f;  ///< Gamma exponent
    static const uint8_t GAMMA_TABLE[256];       ///< Lookup table


    /*
     * -------------------------------------------------------------------------
     * PRIVATE HELPER METHODS
     * -------------------------------------------------------------------------
     */

    /**
     * @brief Apply brightness and gamma to a color value.
     *
     * @param value Raw color value (0-255).
     * @return Adjusted value after brightness and gamma.
     */
    uint8_t applyCorrections(uint8_t value) const;


    /**
     * @brief Write color data to buffer at correct byte positions.
     *
     * @param index   LED index.
     * @param r       Red value.
     * @param g       Green value.
     * @param b       Blue value.
     * @param w       White value (ignored if LED type doesn't have W).
     * @param ww      Warm white value (ignored if not RGBWW).
     * @param cw      Cool white value (ignored if not RGBWW).
     */
    void writeToBuffer(uint16_t index, uint8_t r, uint8_t g, uint8_t b,
                       uint8_t w = 0, uint8_t ww = 0, uint8_t cw = 0);


    /**
     * @brief Calculate bytes per LED based on LED type.
     *
     * @param type LED type enum.
     * @return Bytes per LED (3, 4, or 5).
     */
    static uint8_t calcBytesPerLed(LedType type);


    /**
     * @brief Get default color order for LED type.
     *
     * @param type LED type enum.
     * @return Default ColorOrder for that type.
     */
    static ColorOrder getDefaultOrder(LedType type);


    /*
     * -------------------------------------------------------------------------
     * RMT ENCODER CALLBACKS
     * -------------------------------------------------------------------------
     * 
     * These are used internally by the RMT encoder to convert bytes
     * into timed pulses. You don't call these directly.
     */
    
    /**
     * @brief Create the RMT encoder for LED data.
     *
     * @return true on success.
     */
    bool createEncoder();
};
