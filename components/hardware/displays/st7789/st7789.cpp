/**
 * @file st7789.cpp
 * @brief ST7789 TFT display driver implementation (ESP-IDF).
 *
 * @details
 * Implements SPI communication and drawing primitives for ST7789.
 */

#include "st7789.h"
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "font_5x7.h"

static const char* TAG = "ST7789";

/*
 * =============================================================================
 * ST7789 COMMAND DEFINITIONS
 * =============================================================================
 */

#define ST7789_NOP      0x00
#define ST7789_SWRESET  0x01  // Software reset
#define ST7789_SLPIN    0x10  // Sleep in
#define ST7789_SLPOUT   0x11  // Sleep out
#define ST7789_PTLON    0x12  // Partial mode on
#define ST7789_NORON    0x13  // Normal display mode on
#define ST7789_INVOFF   0x20  // Inversion off
#define ST7789_INVON    0x21  // Inversion on
#define ST7789_DISPOFF  0x28  // Display off
#define ST7789_DISPON   0x29  // Display on
#define ST7789_CASET    0x2A  // Column address set
#define ST7789_RASET    0x2B  // Row address set
#define ST7789_RAMWR    0x2C  // Memory write
#define ST7789_RAMRD    0x2E  // Memory read
#define ST7789_PTLAR    0x30  // Partial area
#define ST7789_VSCRDEF  0x33  // Vertical scrolling definition
#define ST7789_MADCTL   0x36  // Memory access control
#define ST7789_VSCRSADD 0x37  // Vertical scrolling start address
#define ST7789_COLMOD   0x3A  // Interface pixel format
#define ST7789_FRMCTR1  0xB1  // Frame rate control 1
#define ST7789_FRMCTR2  0xB2  // Frame rate control 2
#define ST7789_FRMCTR3  0xB3  // Frame rate control 3
#define ST7789_INVCTR   0xB4  // Display inversion control
#define ST7789_DISSET5  0xB6  // Display function set 5
#define ST7789_PWCTR1   0xC0  // Power control 1
#define ST7789_PWCTR2   0xC1  // Power control 2
#define ST7789_PWCTR3   0xC2  // Power control 3
#define ST7789_PWCTR4   0xC3  // Power control 4
#define ST7789_PWCTR5   0xC4  // Power control 5
#define ST7789_VMCTR1   0xC5  // VCOM control 1
#define ST7789_GMCTRP1  0xE0  // Positive gamma correction
#define ST7789_GMCTRN1  0xE1  // Negative gamma correction

/*
 * =============================================================================
 * CONSTRUCTOR
 * =============================================================================
 */
ST7789::ST7789(uint16_t width, uint16_t height, gpio_num_t mosi_pin, gpio_num_t sck_pin,
               gpio_num_t cs_pin, gpio_num_t dc_pin, gpio_num_t rst_pin, gpio_num_t blk_pin,
               spi_host_device_t spi_host)
    : _disp_width(_width),
      _disp_height(_height),
      _x_offset(0),
      _y_offset(0),
      _mosi_pin(mosi_pin),
      _sck_pin(sck_pin),
      _cs_pin(cs_pin),
      _dc_pin(dc_pin),
      _rst_pin(rst_pin),
      _blk_pin(blk_pin),
      _spi_host(spi_host),
      _spi_device(nullptr),
      _initialized(false),
      _rotation(0),
      _partial_mode(false),
      _scroll_enabled(false),
      _scroll_top_fixed(0),
      _scroll_bottom_fixed(0),
      _scroll_height(0) {
    this->_width  = _width;
    this->_height = _height;
}

/*
 * =============================================================================
 * DESTRUCTOR
 * =============================================================================
 */
ST7789::~ST7789() {
    if (_initialized && spi_device) {
        spi_bus_remove_device(spi_device);
        spi_bus_free(spi_host);
    }
}

/*
 * =============================================================================
 * INITIALIZATION
 * =============================================================================
 */
bool ST7789::init() {
    ESP_LOGI(TAG, "Initializing ST7789 %dx%d (MOSI=%d, SCK=%d, CS=%d, DC=%d, RST=%d, BLK=%d)",
             _disp_width, disp_height, mosi_pin, sck_pin, cs_pin, dc_pin, rst_pin, blk_pin);

    /*
     * -------------------------------------------------------------------------
     * STEP 1: Configure control pins (DC, RST, BLK)
     * -------------------------------------------------------------------------
     */
    gpio_config_t io_conf = {};
    io_conf.mode          = GPIO_MODE_OUTPUT;
    io_conf.pull_up_en    = GPIO_PULLUP_DISABLE;
    io_conf.pull_down_en  = GPIO_PULLDOWN_DISABLE;
    io_conf.intr_type     = GPIO_INTR_DISABLE;

    // DC pin
    io_conf.pin_bit_mask = (1ULL << _dc_pin);
    gpio_config(&io_conf);

    // RST pin
    io_conf.pin_bit_mask = (1ULL << _rst_pin);
    gpio_config(&io_conf);

    // BLK pin (if specified)
    if (blk_pin != GPIO_NUM_NC) {
        io_conf.pin_bit_mask = (1ULL << _blk_pin);
        gpio_config(&io_conf);
        gpio_set_level(blk_pin, 1);  // Backlight on
    }

    /*
     * -------------------------------------------------------------------------
     * STEP 2: Configure SPI bus
     * -------------------------------------------------------------------------
     */
    spi_bus_config_t busConfig = {};
    busConfig.mosi_io_num      = _mosi_pin;
    busConfig.miso_io_num      = -1;  // Not used
    busConfig.sclk_io_num      = _sck_pin;
    busConfig.quadwp_io_num    = -1;
    busConfig.quadhd_io_num    = -1;
    busConfig.max_transfer_sz  = _disp_width * _disp_height * 2 + 8;

    esp_err_t err = spi_bus_initialize(spi_host, &busConfig, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI bus init failed: %s", esp_err_to_name(err));
        return false;
    }

    /*
     * -------------------------------------------------------------------------
     * STEP 3: Add SPI device
     * -------------------------------------------------------------------------
     */
    spi_device_interface_config_t devConfig = {};
    devConfig.clock_speed_hz                = 20 * 1000 * 1000;  // 20 MHz (safe for all boards)
    devConfig.mode                          = 0;                 // SPI mode 0
    devConfig.spics_io_num                  = _cs_pin;
    devConfig.queue_size                    = 7;

    err = spi_bus_add_device(spi_host, &devConfig, &spi_device);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI device add failed: %s", esp_err_to_name(err));
        spi_bus_free(spi_host);
        return false;
    }

    /*
     * -------------------------------------------------------------------------
     * STEP 4: Hardware reset
     * -------------------------------------------------------------------------
     */
    hardwareReset();

    /*
     * -------------------------------------------------------------------------
     * STEP 5: Send initialization sequence
     * -------------------------------------------------------------------------
     */

    sendCommand(ST7789_SWRESET);  // Software reset
    vTaskDelay(pdMS_TO_TICKS(150));

    sendCommand(ST7789_SLPOUT);  // Sleep out
    vTaskDelay(pdMS_TO_TICKS(120));

    sendCommand(ST7789_COLMOD);  // Pixel format
    sendData(0x55);              // 16-bit RGB565
    vTaskDelay(pdMS_TO_TICKS(10));

    sendCommand(ST7789_MADCTL);  // Memory access control
    sendData(0x00);              // Default orientation

    sendCommand(ST7789_INVON);  // Inversion on (looks better on most panels)
    vTaskDelay(pdMS_TO_TICKS(10));

    sendCommand(ST7789_NORON);  // Normal display mode on
    vTaskDelay(pdMS_TO_TICKS(10));

    sendCommand(ST7789_DISPON);  // Display on
    vTaskDelay(pdMS_TO_TICKS(120));

    _initialized = true;

    // Set default offset for 240x280 display
    if (_disp_width == 240 && disp_height == 280) {
        setOffset(0, 20);
    }

    // Clear screen
    fillScreen(COLOR_BLACK);

    ESP_LOGI(TAG, "ST7789 initialized successfully");
    return true;
}

/*
 * =============================================================================
 * LOW-LEVEL SPI FUNCTIONS
 * =============================================================================
 */

void ST7789::hardwareReset() {
    gpio_set_level(rst_pin, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(rst_pin, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(rst_pin, 1);
    vTaskDelay(pdMS_TO_TICKS(120));
}

void ST7789::sendCommand(uint8_t cmd) {
    gpio_set_level(dc_pin, 0);  // Command mode

    spi_transaction_t trans = {};
    trans.length            = 8;
    trans.tx_buffer         = &cmd;
    spi_device_polling_transmit(spi_device, &trans);
}

void ST7789::sendData(uint8_t data) {
    gpio_set_level(dc_pin, 1);  // Data mode

    spi_transaction_t trans = {};
    trans.length            = 8;
    trans.tx_buffer         = &data;
    spi_device_polling_transmit(spi_device, &trans);
}

void ST7789::sendData(const uint8_t* data, size_t len) {
    if (len == 0)
        return;

    gpio_set_level(dc_pin, 1);  // Data mode

    spi_transaction_t trans = {};
    trans.length            = len * 8;
    trans.tx_buffer         = data;
    spi_device_polling_transmit(spi_device, &trans);
}

void ST7789::sendData16(uint16_t data) {
    uint8_t buf[2] = {(uint8_t)(data >> 8), (uint8_t)(data & 0xFF)};
    sendData(buf, 2);
}

void ST7789::setOffset(int16_t x, int16_t y) {
    _x_offset = x;
    _y_offset = y;
    ESP_LOGI(TAG, "Display offset set to (%d, %d)", x, y);
}

void ST7789::setWindow(int16_t x0, int16_t y0, int16_t x1, int16_t y1) {
    // Apply offset
    x0 += _x_offset;
    x1 += _x_offset;
    y0 += _y_offset;
    y1 += _y_offset;

    sendCommand(ST7789_CASET);  // Column address
    sendData16(x0);
    sendData16(x1);

    sendCommand(ST7789_RASET);  // Row address
    sendData16(y0);
    sendData16(y1);

    sendCommand(ST7789_RAMWR);  // Memory write
}

/*
 * =============================================================================
 * DRAWING FUNCTIONS
 * =============================================================================
 */

void ST7789::fillScreen(uint16_t color) {
    fillRect(0, 0, width, height, color);
}

void ST7789::drawPixel(int16_t x, int16_t y, uint16_t color) {
    if (x < 0 || x >= _width || y < 0 || y >= _height)
        return;

    setWindow(x, y, x, y);
    sendData16(color);
}

void ST7789::drawHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
    if (y < 0 || y >= _height || x >= _width)
        return;
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (x + w > _width)
        w = _width - x;
    if (w <= 0)
        return;

    setWindow(x, y, x + w - 1, y);

    uint8_t hi = color >> 8;
    uint8_t lo = color & 0xFF;

    gpio_set_level(dc_pin, 1);

    uint8_t buf[64];
    int bufIdx = 0;

    for (int i = 0; i < w; i++) {
        buf[bufIdx++] = hi;
        buf[bufIdx++] = lo;

        if (bufIdx >= 64) {
            spi_transaction_t trans = {};
            trans.length            = bufIdx * 8;
            trans.tx_buffer         = buf;
            spi_device_polling_transmit(spi_device, &trans);
            bufIdx = 0;
        }
    }

    if (bufIdx > 0) {
        spi_transaction_t trans = {};
        trans.length            = bufIdx * 8;
        trans.tx_buffer         = buf;
        spi_device_polling_transmit(spi_device, &trans);
    }
}

void ST7789::drawVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
    if (x < 0 || x >= _width || y >= _height)
        return;
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (y + h > _height)
        h = _height - y;
    if (h <= 0)
        return;

    setWindow(x, y, x, y + h - 1);

    uint8_t hi = color >> 8;
    uint8_t lo = color & 0xFF;

    gpio_set_level(dc_pin, 1);

    uint8_t buf[64];
    int bufIdx = 0;

    for (int i = 0; i < h; i++) {
        buf[bufIdx++] = hi;
        buf[bufIdx++] = lo;

        if (bufIdx >= 64) {
            spi_transaction_t trans = {};
            trans.length            = bufIdx * 8;
            trans.tx_buffer         = buf;
            spi_device_polling_transmit(spi_device, &trans);
            bufIdx = 0;
        }
    }

    if (bufIdx > 0) {
        spi_transaction_t trans = {};
        trans.length            = bufIdx * 8;
        trans.tx_buffer         = buf;
        spi_device_polling_transmit(spi_device, &trans);
    }
}

void ST7789::drawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t color) {
    if (y0 == y1) {
        if (x0 > x1) {
            int16_t t = x0;
            x0        = x1;
            x1        = t;
        }
        drawHLine(x0, y0, x1 - x0 + 1, color);
        return;
    }
    if (x0 == x1) {
        if (y0 > y1) {
            int16_t t = y0;
            y0        = y1;
            y1        = t;
        }
        drawVLine(x0, y0, y1 - y0 + 1, color);
        return;
    }

    // Bresenham's line algorithm
    int16_t dx  = abs(x1 - x0);
    int16_t dy  = abs(y1 - y0);
    int16_t sx  = (x0 < x1) ? 1 : -1;
    int16_t sy  = (y0 < y1) ? 1 : -1;
    int16_t err = dx - dy;

    while (true) {
        drawPixel(x0, y0, color);

        if (x0 == x1 && y0 == y1)
            break;

        int16_t e2 = 2 * err;
        if (e2 > -dy) {
            err -= dy;
            x0 += sx;
        }
        if (e2 < dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void ST7789::drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
    drawHLine(x, y, w, color);
    drawHLine(x, y + h - 1, w, color);
    drawVLine(x, y, h, color);
    drawVLine(x + w - 1, y, h, color);
}

void ST7789::fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
    if (x >= _width || y >= _height)
        return;
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > _width)
        w = _width - x;
    if (y + h > _height)
        h = _height - y;
    if (w <= 0 || h <= 0)
        return;

    setWindow(x, y, x + w - 1, y + h - 1);

    uint8_t hi = color >> 8;
    uint8_t lo = color & 0xFF;

    gpio_set_level(dc_pin, 1);

    uint8_t buf[512];
    int totalPixels = w * h;
    int pixelsSent  = 0;

    while (pixelsSent < totalPixels) {
        int bufIdx      = 0;
        int pixelsInBuf = 0;

        while (bufIdx < 510 && pixelsSent + pixelsInBuf < totalPixels) {
            buf[bufIdx++] = hi;
            buf[bufIdx++] = lo;
            pixelsInBuf++;
        }

        spi_transaction_t trans = {};
        trans.length            = bufIdx * 8;
        trans.tx_buffer         = buf;
        spi_device_polling_transmit(spi_device, &trans);

        pixelsSent += pixelsInBuf;
    }
}

void ST7789::drawCircle(int16_t cx, int16_t cy, int16_t radius, uint16_t color) {
    int16_t x   = radius;
    int16_t y   = 0;
    int16_t err = 0;

    while (x >= y) {
        drawPixel(cx + x, cy + y, color);
        drawPixel(cx + y, cy + x, color);
        drawPixel(cx - y, cy + x, color);
        drawPixel(cx - x, cy + y, color);
        drawPixel(cx - x, cy - y, color);
        drawPixel(cx - y, cy - x, color);
        drawPixel(cx + y, cy - x, color);
        drawPixel(cx + x, cy - y, color);

        y++;
        if (err <= 0)
            err += 2 * y + 1;
        if (err > 0) {
            x--;
            err -= 2 * x + 1;
        }
    }
}

void ST7789::fillCircle(int16_t cx, int16_t cy, int16_t radius, uint16_t color) {
    drawVLine(cx, cy - radius, 2 * radius + 1, color);

    int16_t x   = radius;
    int16_t y   = 0;
    int16_t err = 0;

    while (x >= y) {
        drawVLine(cx + x, cy - y, 2 * y + 1, color);
        drawVLine(cx - x, cy - y, 2 * y + 1, color);
        drawVLine(cx + y, cy - x, 2 * x + 1, color);
        drawVLine(cx - y, cy - x, 2 * x + 1, color);

        y++;
        if (err <= 0)
            err += 2 * y + 1;
        if (err > 0) {
            x--;
            err -= 2 * x + 1;
        }
    }
}

/*
 * =============================================================================
 * TEXT FUNCTIONS
 * =============================================================================
 */

uint8_t ST7789::drawChar(int16_t x, int16_t y, char c, uint16_t color, uint16_t bg, uint8_t size) {
    if (c < 32 || c > 126)
        c = '?';

    const uint8_t* charData = &FONT_5X7[(c - 32) * 5];

    for (uint8_t col = 0; col < 5; col++) {
        uint8_t colData = charData[col];

        for (uint8_t row = 0; row < 7; row++) {
            uint16_t pixelColor = (colData & (1 << row)) ? color : bg;

            if (size == 1) {
                if (pixelColor != bg || color == bg) {
                    drawPixel(x + col, y + row, pixelColor);
                }
            } else {
                fillRect(x + col * size, y + row * size, size, size, pixelColor);
            }
        }
    }

    // Spacing column
    if (size == 1) {
        for (uint8_t row = 0; row < 7; row++) {
            drawPixel(x + 5, y + row, bg);
        }
    } else {
        fillRect(x + 5 * size, y, size, 7 * size, bg);
    }

    return 6 * size;
}

void ST7789::drawString(int16_t x, int16_t y, const char* str, uint16_t color, uint16_t bg,
                        uint8_t size) {
    int16_t cursorX = x;

    while (*str) {
        if (*str == '\n') {
            y += 8 * size;
            cursorX = x;
        } else {
            cursorX += drawChar(cursorX, y, *str, color, bg, size);
        }
        str++;
    }
}

/*
 * =============================================================================
 * DISPLAY CONTROL
 * =============================================================================
 */

void ST7789::setBacklight(bool on) {
    if (blk_pin != GPIO_NUM_NC) {
        gpio_set_level(blk_pin, on ? 1 : 0);
    }
}

void ST7789::setRotation(uint8_t r) {
    _rotation = r & 3;

    sendCommand(ST7789_MADCTL);

    switch (_rotation) {
        case 0:
            sendData(0x00);
            _width  = _disp_width;
            _height = _disp_height;
            break;
        case 1:
            sendData(0x60);
            _width  = _disp_height;
            _height = _disp_width;
            break;
        case 2:
            sendData(0xC0);
            _width  = _disp_width;
            _height = _disp_height;
            break;
        case 3:
            sendData(0xA0);
            _width  = _disp_height;
            _height = _disp_width;
            break;
    }
}

void ST7789::setInverted(bool invert) {
    sendCommand(invert ? ST7789_INVON : ST7789_INVOFF);
}

/*
 * =============================================================================
 * PARTIAL DISPLAY MODE
 * =============================================================================
 *
 * Only refreshes specified rows. Rest of display holds content but doesn't
 * update. Saves power when only part of screen changes.
 *
 * EXAMPLE:
 *     // Only update bottom status bar
 *     display.setPartialArea(260, 279);
 *     display.fillRect(0, 260, 240, 20, COLOR_BLACK);
 *     display.drawString(10, 265, "12:34", COLOR_WHITE);
 *
 *     display.setNormalMode();  // Back to full screen
 */

void ST7789::setPartialArea(uint16_t startRow, uint16_t endRow) {
    // Clamp to valid range
    if (startRow >= _height)
        startRow = _height - 1;
    if (endRow >= _height)
        endRow = _height - 1;
    if (startRow > endRow) {
        uint16_t tmp = startRow;
        startRow     = endRow;
        endRow       = tmp;
    }

    // Apply Y offset
    startRow += _y_offset;
    endRow += _y_offset;

    // Set partial area
    sendCommand(ST7789_PTLAR);
    sendData16(startRow);
    sendData16(endRow);

    // Enable partial mode
    sendCommand(ST7789_PTLON);
    _partial_mode = true;

    ESP_LOGI(TAG, "Partial mode: rows %d-%d", startRow - _y_offset, endRow - _y_offset);
}

void ST7789::setNormalMode() {
    sendCommand(ST7789_NORON);
    _partial_mode = false;
    ESP_LOGI(TAG, "Normal mode (full display)");
}

bool ST7789::isPartialMode() const {
    return _partial_mode;
}

/*
 * =============================================================================
 * HARDWARE VERTICAL SCROLLING
 * =============================================================================
 *
 * The ST7789 can scroll content in hardware without redrawing — just shift
 * which row of display RAM appears at the top of the screen.
 *
 * USE CASES:
 *     - Terminal/log display (new lines push old ones up)
 *     - Menu scrolling
 *     - Ticker tape / marquee
 *
 * EXAMPLE - Simple terminal:
 *
 *     // Set up: 20px header, 20px footer, middle scrolls
 *     display.setupScroll(20, 20);
 *
 *     int scrollPos = 0;
 *     while (true) {
 *         // Write new line at bottom of scroll area
 *         display.drawString(0, 260 - 20, "New log line", COLOR_WHITE);
 *
 *         // Scroll up by 8 pixels (one text line)
 *         scrollPos = (scrollPos + 8) % display.getScrollHeight();
 *         display.scroll(scrollPos);
 *
 *         vTaskDelay(pdMS_TO_TICKS(1000));
 *     }
 */

void ST7789::setupScroll(uint16_t topFixedRows, uint16_t bottomFixedRows) {
    // The scroll area is everything between top and bottom fixed areas
    // ST7789 needs these to add up to 320 (its max height)
    uint16_t maxHeight = 320;  // ST7789 internal RAM is always 320 rows

    if (topFixedRows + bottomFixedRows >= maxHeight) {
        ESP_LOGE(TAG, "Invalid scroll setup: top + bottom >= 320");
        return;
    }

    _scroll_top_fixed    = topFixedRows;
    _scroll_bottom_fixed = bottomFixedRows;
    _scroll_height       = maxHeight - topFixedRows - bottomFixedRows;

    // Send vertical scrolling definition
    sendCommand(ST7789_VSCRDEF);
    sendData16(topFixedRows);     // Top fixed area
    sendData16(_scroll_height);   // Scroll area height
    sendData16(bottomFixedRows);  // Bottom fixed area

    _scroll_enabled = true;

    ESP_LOGI(TAG, "Scroll setup: top=%d, scroll=%d, bottom=%d", topFixedRows, _scroll_height,
             bottomFixedRows);
}

void ST7789::scroll(uint16_t scrollOffset) {
    if (!_scroll_enabled) {
        ESP_LOGW(TAG, "Call setupScroll() before scroll()");
        return;
    }

    // Wrap offset to scroll area
    scrollOffset = scrollOffset % _scroll_height;

    // Add top fixed area offset
    uint16_t startLine = _scroll_top_fixed + scrollOffset;

    sendCommand(ST7789_VSCRSADD);
    sendData16(startLine);
}

void ST7789::stopScroll() {
    // Reset to no scrolling (line 0 at top)
    sendCommand(ST7789_VSCRSADD);
    sendData16(0);

    _scroll_enabled = false;
    ESP_LOGI(TAG, "Scrolling stopped");
}

uint16_t ST7789::getScrollHeight() const {
    return _scroll_height;
}

uint16_t ST7789::color565(uint8_t r, uint8_t g, uint8_t b) {
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
