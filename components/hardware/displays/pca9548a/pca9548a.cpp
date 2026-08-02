/**
 * @file pca9548a.cpp
 * @brief PCA9548A I2C multiplexer implementation (ESP-IDF).
 *
 * @details
 * Implements I2C communication for PCA9548A/TCA9548A multiplexer.
 * Uses the NEW ESP-IDF I2C master API (i2c_master.h).
 */

/*
 * =============================================================================
 * BEGINNER'S GUIDE: HOW THIS IMPLEMENTATION WORKS
 * =============================================================================
 * 
 * THE MAIN FLOW:
 * 
 *     1. init()           → Create I2C bus, add PCA9548A device, verify comm
 *     2. selectChannel()  → Write channel bitmask to mux
 *     3. (use devices)    → I2C traffic goes through selected channel(s)
 *     4. selectChannel()  → Switch to different channel
 *     ...
 * 
 * The PCA9548A is controlled by a SINGLE REGISTER:
 *     - Write a byte to set which channels are enabled
 *     - Read a byte to see which channels are currently enabled
 *     
 *     Bit 0 = Channel 0, Bit 1 = Channel 1, ... Bit 7 = Channel 7
 * 
 * =============================================================================
 * I2C PROTOCOL FOR PCA9548A
 * =============================================================================
 * 
 * The PCA9548A has the simplest possible I2C interface:
 * 
 *     WRITE (select channels):
 *         [START] [ADDR+W] [ACK] [DATA BYTE] [ACK] [STOP]
 *         
 *         Example: Enable channel 2 only
 *         [START] [0x70+W] [ACK] [0x04] [ACK] [STOP]
 *                                 ^^^^
 *                         0x04 = 0b00000100 = bit 2 set
 * 
 *     READ (get current state):
 *         [START] [ADDR+R] [ACK] [DATA BYTE] [NACK] [STOP]
 * 
 * That's it! No register addresses, no complex commands.
 * 
 * =============================================================================
 * NEW VS OLD I2C API
 * =============================================================================
 * 
 * ESP-IDF has TWO I2C APIs:
 * 
 * OLD API (driver/i2c.h):
 *     - i2c_driver_install()
 *     - i2c_master_write_to_device()
 *     - Each driver creates its own "port"
 *     - Hard to share bus between drivers
 * 
 * NEW API (driver/i2c_master.h):
 *     - i2c_new_master_bus()
 *     - i2c_master_bus_add_device()
 *     - i2c_master_transmit()
 *     - Creates a "bus handle" that can be shared
 *     - Multiple devices on same bus, each with own handle
 * 
 * This driver uses the NEW API so the bus can be shared with SSD1306, etc.
 * 
 * =============================================================================
 */

#include "pca9548a.h"
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static const char* TAG = "PCA9548A";

/*
 * =============================================================================
 * CONSTRUCTOR
 * =============================================================================
 * 
 * Just stores configuration. Actual hardware setup happens in init().
 */
PCA9548A::PCA9548A(gpio_num_t sda_pin, gpio_num_t scl_pin, uint8_t address, gpio_num_t rst_pin,
                   i2c_port_t i2c_port)
    : _sda_pin(sda_pin),
      _scl_pin(scl_pin),
      _address(address),
      _rst_pin(rst_pin),
      _i2c_port(i2c_port),
      _bus_handle(nullptr),
      _dev_handle(nullptr),
      _initialized(false),
      _current_channels(0),
      _mutex(nullptr) {}

/*
 * =============================================================================
 * DESTRUCTOR
 * =============================================================================
 * 
 * Cleans up I2C resources.
 * 
 * WARNING: If other devices are using getBusHandle(), they will become invalid!
 * Make sure to destroy those devices first.
 */
PCA9548A::~PCA9548A() {
    if (_dev_handle) {
        i2c_master_bus_rm_device(_dev_handle);
        _dev_handle = nullptr;
    }
    if (_bus_handle) {
        i2c_del_master_bus(_bus_handle);
        _bus_handle = nullptr;
    }
    if (_mutex) {
        vSemaphoreDelete(_mutex);
        _mutex = nullptr;
    }
    _initialized = false;
}

/*
 * =============================================================================
 * INITIALIZATION
 * =============================================================================
 * 
 * Sets up the I2C bus and verifies communication with the PCA9548A.
 */
bool PCA9548A::init() {
    ESP_LOGI(TAG, "Initializing PCA9548A (SDA=%d, SCL=%d, Addr=0x%02X)", sda_pin, scl_pin, address);

    /*
     * -------------------------------------------------------------------------
     * STEP 1: Configure RST pin if specified
     * -------------------------------------------------------------------------
     * 
     * The reset pin is active-LOW. We drive it HIGH to keep the mux running.
     * If not specified (GPIO_NUM_NC), we skip this step.
     */
    if (rst_pin != GPIO_NUM_NC) {
        gpio_config_t io_conf = {};
        io_conf.mode          = GPIO_MODE_OUTPUT;
        io_conf.pin_bit_mask  = (1ULL << _rst_pin);
        io_conf.pull_up_en    = GPIO_PULLUP_DISABLE;
        io_conf.pull_down_en  = GPIO_PULLDOWN_DISABLE;
        io_conf.intr_type     = GPIO_INTR_DISABLE;

        esp_err_t err = gpio_config(&io_conf);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "RST pin config failed: %s", esp_err_to_name(err));
            return false;
        }

        gpio_set_level(rst_pin, 1);  // Not in reset (active LOW)
        ESP_LOGD(TAG, "RST pin configured on GPIO %d", rst_pin);
    }

    /*
     * -------------------------------------------------------------------------
     * STEP 2: Create mutex for thread safety
     * -------------------------------------------------------------------------
     */
    _mutex = xSemaphoreCreateMutex();
    if (_mutex == nullptr) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return false;
    }

    /*
     * -------------------------------------------------------------------------
     * STEP 3: Create I2C master bus
     * -------------------------------------------------------------------------
     * 
     * This creates the main I2C bus that will be shared with other devices.
     * The bus handle can be retrieved with getBusHandle().
     */
    i2c_master_bus_config_t busConfig      = {};
    busConfig.i2c_port                     = _i2c_port;
    busConfig.sda_io_num                   = _sda_pin;
    busConfig.scl_io_num                   = _scl_pin;
    busConfig.clk_source                   = I2C_CLK_SRC_DEFAULT;
    busConfig.glitch_ignore_cnt            = 7;
    busConfig.flags.enable_internal_pullup = true;

    esp_err_t err = i2c_new_master_bus(&busConfig, &_bus_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus init failed: %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGD(TAG, "I2C bus created successfully");

    /*
     * -------------------------------------------------------------------------
     * STEP 3: Add PCA9548A as a device on the bus
     * -------------------------------------------------------------------------
     * 
     * Each I2C device gets its own "device handle" for communication.
     */
    i2c_device_config_t devConfig = {};
    devConfig.dev_addr_length     = I2C_ADDR_BIT_LEN_7;
    devConfig.device_address      = _address;
    devConfig.scl_speed_hz        = 400000;  // 400kHz (fast mode)

    err = i2c_master_bus_add_device(_bus_handle, &devConfig, &_dev_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add PCA9548A device: %s", esp_err_to_name(err));
        i2c_del_master_bus(_bus_handle);
        _bus_handle = nullptr;
        return false;
    }
    ESP_LOGD(TAG, "PCA9548A device added to bus");

    /*
     * -------------------------------------------------------------------------
     * STEP 4: Verify communication
     * -------------------------------------------------------------------------
     * 
     * Try to disable all channels. If this fails, the mux isn't responding.
     * 
     * Note: We set initialized=true temporarily so writeRegister() works,
     * then set it back to false if verification fails.
     */
    _initialized = true;  // Allow writeRegister to work

    if (!writeRegister(0x00)) {
        ESP_LOGE(TAG, "Failed to communicate with PCA9548A - check wiring!");
        _initialized = false;
        i2c_master_bus_rm_device(_dev_handle);
        _dev_handle = nullptr;
        i2c_del_master_bus(_bus_handle);
        _bus_handle = nullptr;
        return false;
    }

    _current_channels = 0;
    ESP_LOGI(TAG, "PCA9548A initialized successfully");
    return true;
}

/*
 * =============================================================================
 * CHANNEL SELECTION
 * =============================================================================
 */

bool PCA9548A::selectChannel(uint8_t channel) {
    /*
     * selectChannel(2) → enableChannels(0b00000100)
     * selectChannel(5) → enableChannels(0b00100000)
     */
    if (channel >= PCA9548A_NUM_CHANNELS) {
        ESP_LOGE(TAG, "Invalid channel: %d (must be 0-7)", channel);
        return false;
    }

    uint8_t mask = (1 << channel);
    return enableChannels(mask);
}

bool PCA9548A::enableChannels(uint8_t channelMask) {
    if (!_initialized) {
        ESP_LOGE(TAG, "Not initialized");
        return false;
    }

    if (writeRegister(channelMask)) {
        _current_channels = channelMask;
        ESP_LOGD(TAG, "Enabled channels: 0x%02X", channelMask);
        return true;
    }
    return false;
}

bool PCA9548A::disableAll() {
    /*
     * This function can be called in two contexts:
     * 1. During init() to verify communication
     * 2. After init() as a normal operation
     * 
     * We check initialized flag, but we also need the device handle.
     */
    if (!_initialized) {
        ESP_LOGW(TAG, "disableAll called before initialization");
        return false;
    }

    if (!_dev_handle) {
        ESP_LOGE(TAG, "No device handle");
        return false;
    }

    if (writeRegister(0x00)) {
        _current_channels = 0;
        ESP_LOGD(TAG, "All channels disabled");
        return true;
    }
    return false;
}

uint8_t PCA9548A::getEnabledChannels() const {
    if (!_initialized) {
        ESP_LOGE(TAG, "Not initialized");
        return 0xFF;
    }
    return readRegister();
}

bool PCA9548A::isChannelEnabled(uint8_t channel) const {
    if (channel >= PCA9548A_NUM_CHANNELS) {
        return false;
    }
    uint8_t channels = getEnabledChannels();
    if (channels == 0xFF) {
        return false;  // Error reading
    }
    return (channels & (1 << channel)) != 0;
}

/*
 * =============================================================================
 * RESET
 * =============================================================================
 * 
 * Hardware reset via the RST pin.
 * The PCA9548A RST is active-LOW, so we pulse it LOW then back HIGH.
 */

void PCA9548A::reset() {
    if (rst_pin == GPIO_NUM_NC) {
        ESP_LOGW(TAG, "Reset pin not configured - cannot reset");
        return;
    }

    ESP_LOGI(TAG, "Resetting PCA9548A via RST pin");

    // Pulse reset LOW for at least 6ns (datasheet minimum)
    // We use 10ms to be safe
    gpio_set_level(rst_pin, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(rst_pin, 1);
    vTaskDelay(pdMS_TO_TICKS(10));

    // After reset, all channels are disabled
    _current_channels = 0;

    ESP_LOGI(TAG, "Reset complete");
}

/*
 * =============================================================================
 * CHANNEL SCANNING
 * =============================================================================
 * 
 * Scan a channel for I2C devices by probing each address.
 * Useful for debugging and discovering connected devices.
 */

uint8_t PCA9548A::scanChannel(uint8_t channel, uint8_t* addresses, uint8_t maxAddresses) {
    if (!_initialized) {
        ESP_LOGE(TAG, "Not initialized");
        return 0;
    }

    if (channel >= PCA9548A_NUM_CHANNELS) {
        ESP_LOGE(TAG, "Invalid channel: %d", channel);
        return 0;
    }

    // Select the channel to scan
    if (!selectChannel(channel)) {
        ESP_LOGE(TAG, "Failed to select channel %d", channel);
        return 0;
    }

    uint8_t found = 0;
    ESP_LOGI(TAG, "Scanning channel %d for I2C devices...", channel);

    /*
     * Scan address range 0x08 to 0x77 (valid 7-bit addresses).
     * 0x00-0x07 are reserved, 0x78-0x7F are reserved for 10-bit addressing.
     */
    for (uint8_t addr = 0x08; addr < 0x78; addr++) {
        // Skip our own address (the PCA9548A)
        if (addr == address) {
            continue;
        }

        // Try to probe the address by adding it as a device
        i2c_device_config_t probeConfig = {};
        probeConfig.dev_addr_length     = I2C_ADDR_BIT_LEN_7;
        probeConfig.device_address      = addr;
        probeConfig.scl_speed_hz        = 100000;  // 100kHz for safety

        i2c_master_dev_handle_t probeHandle = nullptr;
        esp_err_t err = i2c_master_bus_add_device(_bus_handle, &probeConfig, &probeHandle);
        if (err != ESP_OK) {
            continue;  // Failed to add device, skip
        }

        // Try to transmit a single byte (address probe)
        uint8_t dummy = 0;
        err           = i2c_master_transmit(probeHandle, &dummy, 1, 50);

        // Clean up the probe handle
        i2c_master_bus_rm_device(probeHandle);

        if (err == ESP_OK) {
            ESP_LOGI(TAG, "  Found device at 0x%02X", addr);
            if (found < maxAddresses && addresses != nullptr) {
                addresses[found] = addr;
            }
            found++;
        }
    }

    ESP_LOGI(TAG, "Scan complete: found %d device(s) on channel %d", found, channel);
    return found;
}

/*
 * =============================================================================
 * LOW-LEVEL I2C COMMUNICATION
 * =============================================================================
 */

bool PCA9548A::writeRegister(uint8_t value) {
    if (!_dev_handle) {
        ESP_LOGE(TAG, "No device handle");
        return false;
    }

    if (_mutex) {
        xSemaphoreTake(_mutex, pdMS_TO_TICKS(100));
    }

    esp_err_t err = i2c_master_transmit(_dev_handle, &value, 1, pdMS_TO_TICKS(100));

    if (_mutex) {
        xSemaphoreGive(_mutex);
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C write failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

uint8_t PCA9548A::readRegister() const {
    if (!_dev_handle) {
        ESP_LOGE(TAG, "No device handle");
        return 0xFF;
    }

    if (_mutex) {
        xSemaphoreTake(_mutex, pdMS_TO_TICKS(100));
    }

    uint8_t value = 0xFF;
    esp_err_t err = i2c_master_receive(_dev_handle, &value, 1, pdMS_TO_TICKS(100));

    if (_mutex) {
        xSemaphoreGive(_mutex);
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C read failed: %s", esp_err_to_name(err));
        return 0xFF;
    }
    return value;
}
