/**
 * @file pca9548a.h
 * @brief PCA9548A I2C multiplexer driver for ESP32 (ESP-IDF).
 *
 * @details
 * This component handles PCA9548A 8-channel I2C multiplexer.
 * Allows connecting multiple I2C devices with the same address.
 *
 * @note
 * - 8 channels (0-7)
 * - Each channel is independent I2C bus
 * - Can enable multiple channels at once
 * - Uses the NEW ESP-IDF I2C master API (i2c_master.h)
 *
 * @par Supported hardware
 * - PCA9548A breakout boards
 * - TCA9548A (same chip, different manufacturer)
 */

/*
 * =============================================================================
 * BEGINNER'S GUIDE: I2C MULTIPLEXER
 * =============================================================================
 * 
 * =============================================================================
 * THE PROBLEM
 * =============================================================================
 * 
 *     I2C devices have fixed addresses. What if you want 4 SSD1306 displays?
 *     They all have address 0x3C - you can't put them on the same bus!
 *     
 *         ESP32 ─── I2C Bus ─┬─ SSD1306 (0x3C)  ✓
 *                            ├─ SSD1306 (0x3C)  ✗ CONFLICT!
 *                            ├─ SSD1306 (0x3C)  ✗ CONFLICT!
 *                            └─ SSD1306 (0x3C)  ✗ CONFLICT!
 * 
 * =============================================================================
 * THE SOLUTION: I2C MULTIPLEXER
 * =============================================================================
 * 
 *     PCA9548A sits between ESP32 and devices, routing I2C to one channel:
 *     
 *         ESP32 ─── I2C ─── PCA9548A ─┬─ CH0 ─── SSD1306 (0x3C)
 *                          (0x70)     ├─ CH1 ─── SSD1306 (0x3C)
 *                                     ├─ CH2 ─── SSD1306 (0x3C)
 *                                     ├─ CH3 ─── SSD1306 (0x3C)
 *                                     ├─ CH4 ─── (empty)
 *                                     ├─ CH5 ─── (empty)
 *                                     ├─ CH6 ─── (empty)
 *                                     └─ CH7 ─── (empty)
 *     
 *     To talk to display on CH2:
 *         1. Tell PCA9548A: "enable channel 2"
 *         2. Talk to SSD1306 normally at 0x3C
 *         3. PCA9548A routes traffic to CH2 only
 * 
 * =============================================================================
 * HOW THE PCA9548A WORKS INTERNALLY
 * =============================================================================
 * 
 *     The PCA9548A has 8 "switches" that connect/disconnect each channel:
 *     
 *         Main I2C Bus (SDA/SCL)
 *              │
 *              ▼
 *     ┌────────────────────┐
 *     │      PCA9548A      │
 *     │                    │
 *     │  ┌─────┐  ┌─────┐  │
 *     │  │ SW0 │  │ SW1 │  │ ...etc for all 8 channels
 *     │  └──┬──┘  └──┬──┘  │
 *     └─────│────────│─────┘
 *           ▼        ▼
 *         CH0      CH1       (each has SDA + SCL)
 *           │        │
 *         OLED     Sensor
 *     
 *     Control Register (1 byte):
 *         Bit 0 = Channel 0 ON/OFF
 *         Bit 1 = Channel 1 ON/OFF
 *         ...
 *         Bit 7 = Channel 7 ON/OFF
 *         
 *     Write 0x01 → Only CH0 enabled
 *     Write 0x05 → CH0 and CH2 enabled (binary: 00000101)
 *     Write 0x00 → All channels disabled
 * 
 * =============================================================================
 * ADDRESS PINS (A0, A1, A2)
 * =============================================================================
 * 
 *     PCA9548A address is 0x70 + (A2 A1 A0 in binary):
 *     
 *         A2  A1  A0    Address
 *         ──  ──  ──    ───────
 *         0   0   0     0x70 (default - all to GND)
 *         0   0   1     0x71
 *         0   1   0     0x72
 *         0   1   1     0x73
 *         1   0   0     0x74
 *         1   0   1     0x75
 *         1   1   0     0x76
 *         1   1   1     0x77
 *     
 *     You can have up to 8 multiplexers = 64 channels!
 * 
 * =============================================================================
 * WIRING
 * =============================================================================
 * 
 *     PCA9548A        ESP32
 *     ────────        ─────
 *     VIN             3.3V
 *     GND             GND
 *     SDA             GPIO (I2C SDA)
 *     SCL             GPIO (I2C SCL)
 *     RST             3.3V (or GPIO for reset control)
 *     A0              GND (or 3.3V to change address)
 *     A1              GND
 *     A2              GND
 *     
 *     Channel outputs (directly to I2C devices):
 *     SD0/SC0         Device on channel 0 (SDA/SCL)
 *     SD1/SC1         Device on channel 1
 *     ...etc
 * 
 * =============================================================================
 * USAGE EXAMPLE (WITH SSD1306 DISPLAYS)
 * =============================================================================
 * 
 *     #include "pca9548a.h"
 *     #include "ssd1306.h"
 *     
 *     void app_main() {
 *         // Create and initialize the multiplexer
 *         PCA9548A mux(GPIO_NUM_5, GPIO_NUM_6);  // SDA, SCL
 *         mux.init();
 *         
 *         // Create displays using the mux's bus handle
 *         // Note: SSD1306 must support shared bus mode!
 *         SSD1306 display0(mux.getBusHandle(), 0x3C);
 *         SSD1306 display1(mux.getBusHandle(), 0x3C);
 *         
 *         // Initialize display on channel 0
 *         mux.selectChannel(0);
 *         display0.init();
 *         display0.drawString(0, 0, "Display 0");
 *         display0.update();
 *         
 *         // Switch to channel 1, initialize that display
 *         mux.selectChannel(1);
 *         display1.init();
 *         display1.drawString(0, 0, "Display 1");
 *         display1.update();
 *         
 *         // Now you can switch channels and update each display
 *         while (1) {
 *             mux.selectChannel(0);
 *             display0.clear();
 *             display0.drawString(0, 0, "Hello from 0!");
 *             display0.update();
 *             
 *             mux.selectChannel(1);
 *             display1.clear();
 *             display1.drawString(0, 0, "Hello from 1!");
 *             display1.update();
 *             
 *             vTaskDelay(pdMS_TO_TICKS(1000));
 *         }
 *     }
 * 
 * =============================================================================
 * IMPORTANT NOTES
 * =============================================================================
 * 
 * 1. BUS SHARING:
 *    This driver uses the NEW ESP-IDF I2C master API (i2c_master.h).
 *    Devices that want to share the bus MUST also use the new API,
 *    or have a constructor that accepts i2c_master_bus_handle_t.
 *    
 *    The OLD I2C API (i2c_driver_install) is INCOMPATIBLE.
 * 
 * 2. CHANNEL SELECTION:
 *    Always select the channel BEFORE communicating with the device.
 *    The mux routes ALL I2C traffic to the selected channel(s).
 * 
 * 3. MULTIPLE CHANNELS:
 *    You can enable multiple channels at once with enableChannels().
 *    This is useful for broadcasting to multiple identical devices.
 *    But be careful: all devices will respond, causing bus contention
 *    if they have the same address!
 * 
 * 4. RESET PIN:
 *    The reset pin is optional but recommended. It allows you to
 *    recover from a stuck bus condition.
 * 
 * =============================================================================
 */

#pragma once

#include <driver/i2c_master.h>
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stdint.h>

/**
 * @brief Default I2C address (A0=A1=A2=GND)
 */
#define PCA9548A_DEFAULT_ADDR 0x70

/**
 * @brief Number of channels
 */
#define PCA9548A_NUM_CHANNELS 8

/**
 * @class PCA9548A
 * @brief PCA9548A I2C multiplexer driver.
 *
 * @details
 * Provides:
 * - Channel selection (0-7)
 * - Multi-channel enable
 * - Channel disable
 * - Reset control
 * - I2C bus handle for sharing with other devices
 *
 * Uses the NEW ESP-IDF I2C master API (i2c_master.h).
 */
class PCA9548A {
public:
    /**
     * @brief Construct a new PCA9548A instance.
     *
     * @param sdaPin GPIO for I2C SDA.
     * @param sclPin GPIO for I2C SCL.
     * @param address I2C address (0x70-0x77, default 0x70).
     * @param rstPin GPIO for reset (GPIO_NUM_NC to skip).
     * @param i2cPort I2C port number (default: I2C_NUM_0).
     *
     * @note
     * Does not initialize hardware. Call init() to set up I2C and mux.
     */
    PCA9548A(gpio_num_t sda_pin, gpio_num_t scl_pin, uint8_t address = PCA9548A_DEFAULT_ADDR,
             gpio_num_t rst_pin = GPIO_NUM_NC, i2c_port_t i2c_port = I2C_NUM_0);

    /**
     * @brief Destroy the PCA9548A instance.
     *
     * @details
     * Removes the mux device from the I2C bus and deletes the bus.
     * Any devices using getBusHandle() will become invalid!
     */
    ~PCA9548A();

    /**
     * @brief Initialize I2C and multiplexer.
     *
     * @return true if successful, false on error.
     *
     * @details
     * - Configures RST pin if specified
     * - Creates I2C master bus
     * - Adds PCA9548A device to bus
     * - Verifies communication by disabling all channels
     */
    bool init();

    /**
     * @brief Select a single channel (disables all others).
     *
     * @param channel Channel number (0-7).
     * @return true if successful, false on error or invalid channel.
     *
     * @note
     * This is the most common operation. After calling this, all I2C
     * traffic goes to the selected channel only.
     */
    bool selectChannel(uint8_t channel);

    /**
     * @brief Enable specific channels (bitmask).
     *
     * @param channelMask Bitmask of channels (bit 0 = CH0, bit 7 = CH7).
     * @return true if successful.
     *
     * @note
     * Multiple channels can be enabled simultaneously.
     * Example: enableChannels(0b00000101) enables CH0 and CH2.
     *
     * @warning
     * If multiple devices on different channels have the same address,
     * enabling multiple channels will cause bus contention!
     */
    bool enableChannels(uint8_t channelMask);

    /**
     * @brief Disable all channels.
     *
     * @return true if successful.
     *
     * @note
     * After calling this, NO I2C traffic reaches any downstream device.
     */
    bool disableAll();

    /**
     * @brief Get currently enabled channels.
     *
     * @return Bitmask of enabled channels, or 0xFF on error.
     */
    uint8_t getEnabledChannels() const;

    /**
     * @brief Check if a specific channel is enabled.
     *
     * @param channel Channel number (0-7).
     * @return true if enabled, false otherwise.
     */
    bool isChannelEnabled(uint8_t channel) const;

    /**
     * @brief Hardware reset the multiplexer.
     *
     * @note
     * Only works if RST pin was specified in constructor.
     * After reset, all channels are disabled.
     */
    void reset();

    /**
     * @brief Scan for devices on a specific channel.
     *
     * @param channel Channel to scan (0-7).
     * @param addresses Array to store found addresses.
     * @param maxAddresses Max addresses to find.
     * @return Number of devices found.
     *
     * @note
     * This probes each address from 0x08 to 0x77 on the selected channel.
     * Useful for debugging and discovering connected devices.
     */
    uint8_t scanChannel(uint8_t channel, uint8_t* addresses, uint8_t maxAddresses);

    /**
     * @brief Get the I2C bus handle for sharing with other drivers.
     *
     * @return I2C master bus handle.
     *
     * @note
     * Use this to pass the bus to other drivers that support shared bus mode.
     * Example:
     * @code
     *     SSD1306 display(mux.getBusHandle(), 0x3C);
     * @endcode
     *
     * @warning
     * The returned handle is only valid while this PCA9548A object exists.
     * Do not delete the PCA9548A while other devices are using the bus!
     */
    i2c_master_bus_handle_t getBusHandle() const { return _bus_handle; }

    /**
     * @brief Check if the multiplexer is initialized.
     *
     * @return true if init() succeeded, false otherwise.
     */
    bool isInitialized() const { return _initialized; }

private:
    gpio_num_t _sda_pin;                  // I2C SDA pin
    gpio_num_t _scl_pin;                  // I2C SCL pin
    uint8_t _address;                     // I2C address (0x70-0x77)
    gpio_num_t _rst_pin;                  // Reset pin (or GPIO_NUM_NC)
    i2c_port_t _i2c_port;                 // I2C port number
    i2c_master_bus_handle_t _bus_handle;  // I2C bus handle (owned)
    i2c_master_dev_handle_t _dev_handle;  // PCA9548A device handle
    bool _initialized;                    // Initialization state
    uint8_t _current_channels;            // Currently enabled channels (bitmask)
    SemaphoreHandle_t _mutex;             // Thread safety mutex for I2C operations

    /**
     * @brief Write channel selection register.
     *
     * @param value Channel bitmask to write.
     * @return true if I2C write succeeded.
     */
    bool writeRegister(uint8_t value);

    /**
     * @brief Read channel selection register.
     *
     * @return Current channel bitmask, or 0xFF on error.
     */
    uint8_t readRegister() const;
};
