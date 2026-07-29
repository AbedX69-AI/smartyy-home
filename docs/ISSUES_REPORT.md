# ESP32 Smart Home Ecosystem - Comprehensive Issues Report

## Summary

| Category             | Total | Fixed | Open |
| -------------------- | ----- | ----- | ---- |
| Critical (blocking)  | 2     | 2 ✅  | 0    |
| High (should fix)    | 8     | 8 ✅  | 0    |
| Medium (nice to fix) | 12    | 2 ✅  | 10   |
| Low (minor)          | 6     | 0     | 6    |

**All critical and high priority issues have been resolved.** See `_archive/firmware_root/AUDIT_RESULTS.md` for verification details.

---

## CRITICAL ISSUES (Blocking)

### 1. ✅ FIXED — I2C API Incompatibility - SSD1306 + PCA9548A

**Files:** `ssd1306.cpp`, `pca9548a.cpp`

**Problem:** SSD1306 uses OLD I2C API (`i2c_driver_install`), PCA9548A uses NEW API (`i2c_new_master_bus`). They CANNOT share the same I2C bus.

**Impact:** Cannot use multiple SSD1306 displays via I2C multiplexer - the primary use case for PCA9548A.

**Fix:** Added second constructor to SSD1306 that accepts `i2c_master_bus_handle_t`. **VERIFIED in AUDIT_RESULTS.md.**

---

### 2. ✅ FIXED — Mutex Deadlock Risk - Buzzer & Vibration

**Files:** `buzzer.cpp`, `vibration.cpp`

**Problem:** `killCurrentTask()` calls `vTaskDelete()` on a task that might be holding the mutex.

```cpp
// Current dangerous code:
void Buzzer::killCurrentTask() {
    if (taskHandle != NULL) {
        vTaskDelete(taskHandle);  // Task might hold mutex!
        taskHandle = NULL;
    }
    setOutput(0, 0);
}
```

**Impact:** If task is deleted while holding mutex → mutex locked forever → system hang.

**Fix:** Implemented graceful task termination with `stopRequested` flag. Tasks now self-delete via `vTaskDelete(NULL)`. **VERIFIED in AUDIT_RESULTS.md.**

---

## HIGH PRIORITY ISSUES

### 3. ✅ FIXED — Font Table Duplication (Flash Waste)

**Files:** `ssd1306.cpp`, `gc9a01.cpp`, `ili9341.cpp`, `st7789.cpp`, `ssd1357.cpp`, `epaper.cpp`

**Problem:** Identical `font5x7[]` array (475 bytes) duplicated in 6 files.

**Impact:** ~2.8KB wasted flash (6 × 475 bytes).

**Fix:** Created shared header `components/shared/font_5x7.h`. **VERIFIED in AUDIT_RESULTS.md.**

---

### 4. ✅ FIXED — Gamma Table Duplication

**Files:** `pwm_dimmer.cpp`, `mosfet_driver.cpp`

**Problem:** Identical `gammaTable[101]` (202 bytes) duplicated in both files.

**Impact:** ~400 bytes wasted flash.

**Fix:** Created shared header `components/shared/gamma_correction.h`. **VERIFIED in AUDIT_RESULTS.md.**

---

### 5. ✅ FIXED — Inconsistent init() Return Types

**Files:** Multiple

All `init()` methods now return `bool`:

- `encoder.h`: `bool init();`
- `buzzer.h`: `bool init();`
- `vibration.h`: `bool init();`
- `touch.h`: `bool init();`
- `button.h`: `bool init();`
- `relay.h`: `bool init();`
- `pwm_dimmer.h`: `bool init();`
- `mosfet_driver.h`: `bool init();`
- `xpt2046.h`: `bool init();`

**VERIFIED in AUDIT_RESULTS.md.**

---

### 6. ✅ FIXED — No Thread Safety in PCA9548A

**File:** `pca9548a.cpp`

**Problem:** No mutex protection for I2C operations.

**Fix:** Added `SemaphoreHandle_t mutex` with `xSemaphoreTake`/`xSemaphoreGive` wrapping all I2C operations. **VERIFIED in AUDIT_RESULTS.md.**

---

### 7. ✅ FIXED — No Thread Safety in RoomRegistry

**File:** `room_registry.cpp`

**Problem:** No mutex around `addDevice()`, `removeDevice()`, `save()` operations.

**Fix:** Added mutex protection to all state-modifying operations: `addDevice()`, `removeDevice()`, `save()`, `getRoom()`, `assignDevice()`, `unassignDevice()`. **VERIFIED in AUDIT_RESULTS.md.**

---

### 8. ✅ FIXED — XPT2046 IRQ Pin Not Used

**File:** `xpt2046.cpp`

**Problem:** IRQ pin was configured but `isTouched()` used polling debug hack.

**Fix:** Enabled IRQ-based detection: `return gpio_get_level(irqPin) == 0;`. Debug hack removed. **VERIFIED in AUDIT_RESULTS.md.**

---

### 9. ✅ FIXED — SSD1357 Display Offset Disabled

**File:** `ssd1357.cpp`

**Problem:** Display offset code was commented out; content appeared in wrong position on AliExpress modules.

**Fix:** Enabled offset: `X_OFF = 30` applied to column addresses in `setWindow()`. **VERIFIED in AUDIT_RESULTS.md.**

---

### 10. ✅ FIXED — Encoder Static Instance Pointer Unused

**File:** `encoder.h`

**Problem:** Unused `static RotaryEncoder* instance` declaration.

**Fix:** Removed. **VERIFIED in AUDIT_RESULTS.md.**

---

## MEDIUM PRIORITY ISSUES

### 11. ✅ FIXED — MAX98357 Missing Error Check After Clock Reconfig

**File:** `max98357.cpp`

**Problem:** Channel was re-enabled even when clock reconfig failed.

**Fix:** Channel now left disabled on error, returns false immediately. **VERIFIED in AUDIT_RESULTS.md.**

---

### 12. ✅ FIXED — Video Streamer Buffer Size

**File:** `video_streamer.cpp`

**Problem:** Buffer (128 bytes) could overflow with large content-length values.

**Fix:** Increased to 256 bytes. **VERIFIED in AUDIT_RESULTS.md.**

---

### 13. playMelody() / playPattern() Silent Failures

**Files:** `buzzer.cpp`, `vibration.cpp`

**Problem:** These methods log errors but return `void`.

**Impact:** Callers can't detect if melody/pattern actually started.

**Fix:** Return `bool` to indicate success/failure.

---

### 14. E-Paper Missing Delay After Master Activation

**File:** `epaper.cpp` (line 344)

**Problem:**

```cpp
sendCommand(CMD_MASTER_ACTIVATION);
waitBusy();  // Some datasheets recommend short delay BEFORE polling
```

**Impact:** Potential timing issues on some e-paper panels.

**Fix:** Add small delay (1-10ms) between activation command and busy polling.

---

### 15. main.cpp Uses Different Gamma Table

**File:** `main.cpp` (line 83-90)

**Problem:** Smart light builds gamma table at runtime:

```cpp
static uint16_t gammaTable[256];
static void buildGammaTable() {
    for (int i = 0; i < 256; i++) {
        float normalized = (float)i / 255.0f;
        float corrected = powf(normalized, 2.2f);
        gammaTable[i] = (uint16_t)(corrected * PWM_MAX_DUTY);
    }
}
```

While `pwm_dimmer.cpp` uses precomputed 0-100 table.

**Impact:** Inconsistency, runtime computation vs precomputed.

**Fix:** Use shared precomputed table scaled appropriately.

---

### 16. disableAll() Logic in PCA9548A

**File:** `pca9548a.cpp` (line 162-174)

**Problem:** Confusing early-return logic:

```cpp
bool PCA9548A::disableAll() {
    if (!initialized && !devHandle) {
        // During init, devHandle exists but initialized is false
        // Allow this to proceed for init verification
    }  // ← Does nothing! Falls through anyway

    if (writeRegister(0x00)) {
        // ...
    }
}
```

**Fix:** Clarify the logic - either return false or remove misleading comment. _(Fixed in provided version)_

---

### 17. LVGL Buffer Allocation Without Check

**File:** Referenced in architecture (not in provided files)

**Problem:** If PSRAM unavailable, `heap_caps_malloc(MALLOC_CAP_DMA)` returns NULL.

**Fix:** Check allocation result before using buffers.

---

### 18. MQTT Bridge State Re-publish

**File:** Referenced in architecture

**Problem:** After reconnect, doesn't re-publish current device states.

**Fix:** In `MQTT_EVENT_CONNECTED` handler, publish all current states.

---

### 19. Doorbell ESP-NOW Channel Synchronization

**File:** Referenced in architecture

**Problem:** Indoor/outdoor units must be on same WiFi channel for ESP-NOW.

**Fix:** Add channel negotiation or auto-discovery mechanism.

---

### 20. Motion Detector JPEG Approximation

**File:** Referenced in architecture

**Problem:** Uses crude RGB565 approximation for motion detection.

**Impact:** Acceptable for simple use but inaccurate for precise detection.

**Fix:** Document as known limitation or implement proper conversion.

---

### 21. Config Store - No Validation

**File:** `config_store.cpp`

**Problem:** Values read from NVS aren't validated for bounds.

**Impact:** Corrupted NVS could cause crashes.

**Fix:** Add bounds checking when reading stored values.

---

### 22. Scene Engine - No Undo

**File:** `scene_engine.cpp`

**Problem:** No way to restore previous state after scene activation.

**Fix:** Store previous state before applying scene.

---

## LOW PRIORITY ISSUES

### 23. Missing const Qualifiers on Getters

**Files:** Various

**Problem:** Getters like `getWidth()`, `getHeight()` should be `const`.

**Fix:** Add `const` qualifier to all accessor methods that don't modify state.

---

### 24. Magic Numbers in Various Files

**Files:** Various

**Problem:** Hard-coded values like `100`, `50`, `1000` without named constants.

**Fix:** Create named constants with descriptive names.

---

### 25. Inconsistent Logging Levels

**Files:** Various

**Problem:** Some files use `ESP_LOGI` for debugging, others use `ESP_LOGD`.

**Fix:** Standardize: `ESP_LOGD` for trace/debug, `ESP_LOGI` for significant events.

---

### 26. No Doxygen for Internal Functions

**Files:** Various

**Problem:** Private helper functions lack documentation.

**Fix:** Add brief Doxygen comments to all internal functions.

---

### 27. Unused Includes

**Files:** Various

**Problem:** Some files include headers they don't use.

**Fix:** Audit and remove unused includes.

---

### 28. CMakeLists.txt Missing Component Dependencies

**File:** `CMakeLists.txt`

**Problem:** May not explicitly list all required ESP-IDF components.

**Fix:** Audit and add missing `REQUIRES` entries.

---

## RECOMMENDED FILE STRUCTURE

```
smart-home-esp32/
├── components/
│   ├── shared/
│   │   ├── font_5x7.h           # NEW: Shared font
│   │   └── gamma_correction.h   # NEW: Shared gamma table
│   ├── core/
│   │   ├── device_registry/
│   │   ├── message_protocol/
│   │   ├── config_store/
│   │   ├── event_logger/
│   │   ├── room_registry/       # ADD: mutex
│   │   └── ...
│   ├── wireless/
│   │   └── ...
│   ├── input/
│   │   ├── button/              # FIX: init() → bool
│   │   ├── encoder/             # FIX: init() → bool, remove static instance
│   │   ├── touch/               # FIX: init() → bool
│   │   └── xpt2046/             # FIX: enable IRQ detection
│   ├── output/
│   │   ├── relay/               # FIX: init() → bool
│   │   ├── pwm_dimmer/          # OK
│   │   ├── mosfet_driver/       # FIX: use shared gamma
│   │   ├── buzzer/              # FIX: init() → bool, mutex deadlock
│   │   ├── vibration/           # FIX: init() → bool, mutex deadlock
│   │   └── max98357/            # FIX: error handling
│   └── display/
│       ├── ssd1306/             # FIX: dual I2C mode
│       ├── ssd1357/             # FIX: enable offset
│       ├── ili9341/             # FIX: use shared font
│       ├── gc9a01/              # FIX: use shared font
│       ├── st7789/              # FIX: use shared font
│       ├── epaper/              # FIX: use shared font, add delay
│       └── pca9548a/            # FIX: add mutex
└── examples/
    └── ...
```

---

## PRIORITY ORDER FOR FIXES

1. **SSD1306 + PCA9548A I2C compatibility** (Critical - blocks multiplexer use)
2. **Buzzer/Vibration mutex deadlock** (Critical - can hang system)
3. **Standardize init() return types** (High - reliability)
4. **Add thread safety to PCA9548A and RoomRegistry** (High - stability)
5. **Fix XPT2046 IRQ detection** (High - performance)
6. **Extract shared font and gamma tables** (High - flash savings)
7. **Fix SSD1357 display offset** (Medium - visual correctness)
8. **Remaining medium/low issues** (Nice to have)

---

## FILES THAT ARE GOOD (No Changes Needed)

- `device_registry.cpp/h` - Well structured, proper documentation
- `message_protocol.cpp/h` - Clean implementation
- `esp_now_manager.cpp/h` - Good architecture
- `wifi_manager.cpp/h` - Comprehensive
- `wifi_http_server.cpp/h` - Functional
- `ota_manager.cpp/h` - Production-ready
- `ble_manager.cpp/h` - Solid implementation
- `lora_sx1262.cpp/h` - Well documented
- `scheduler.cpp/h` - Simple and effective
- `scene_engine.cpp/h` - Works as designed
- `camera.cpp/h` - Good implementation
- `video_streamer.cpp/h` - Minor buffer issue only

---

_Report generated from review of 56 project files._
