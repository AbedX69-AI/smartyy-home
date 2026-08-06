/*
 * =============================================================================
 * FILE:        config_store.cpp
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-17
 * VERSION:     1.0.0
 * =============================================================================
 */

#include "config_store.h"

static const char* TAG = "ConfigStore";

/* =============================================================================
 * SINGLETON
 * ========================================================================== */

ConfigStore& ConfigStore::instance() {
    static ConfigStore inst;
    return inst;
}

ConfigStore::ConfigStore() : _handle(0), _open(false), _change_cb(nullptr) {}

ConfigStore::~ConfigStore() {
    if (_open) {
        nvs_close(_handle);
    }
}

/* =============================================================================
 * LIFECYCLE
 * ========================================================================== */

esp_err_t ConfigStore::begin(const char* ns) {
    if (_open)
        return ESP_OK;

    /* Initialize NVS flash (safe to call multiple times) */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS partition issue, erasing...");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Open namespace */
    ret = nvs_open(ns, NVS_READWRITE, &_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS open \"%s\" failed: %s", ns, esp_err_to_name(ret));
        return ret;
    }

    _open = true;
    ESP_LOGI(TAG, "Config store open (namespace: \"%s\")", ns);
    return ESP_OK;
}

esp_err_t ConfigStore::commit() {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    return nvs_commit(_handle);
}

esp_err_t ConfigStore::eraseAll() {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    esp_err_t ret = nvs_erase_all(_handle);
    if (ret == ESP_OK) {
        ret = nvs_commit(_handle);
        ESP_LOGW(TAG, "All config erased (factory reset)");
    }
    return ret;
}

esp_err_t ConfigStore::eraseKey(const char* key) {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    esp_err_t ret = nvs_erase_key(_handle, key);
    if (ret == ESP_OK)
        nvs_commit(_handle);
    return ret;
}

bool ConfigStore::exists(const char* key) {
    if (!_open)
        return false;
    /* Try to get the size of the value — if it exists, we get ESP_OK */
    size_t len    = 0;
    esp_err_t ret = nvs_get_str(_handle, key, nullptr, &len);
    if (ret == ESP_OK || ret == ESP_ERR_NVS_INVALID_LENGTH)
        return true;

    /* Try as integer */
    uint8_t dummy;
    ret = nvs_get_u8(_handle, key, &dummy);
    if (ret == ESP_OK)
        return true;

    /* Try as blob */
    ret = nvs_get_blob(_handle, key, nullptr, &len);
    return (ret == ESP_OK || ret == ESP_ERR_NVS_INVALID_LENGTH);
}

bool ConfigStore::isOpen() const {
    return _open;
}

/* =============================================================================
 * STRING
 * ========================================================================== */

esp_err_t ConfigStore::setString(const char* key, const char* value) {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    esp_err_t ret = nvs_set_str(_handle, key, value);
    if (ret == ESP_OK) {
        nvs_commit(_handle);
        notifyChange(key);
    }
    return ret;
}

esp_err_t ConfigStore::getString(const char* key, char* out, size_t max_len,
                                 const char* default_val) {
    if (!_open) {
        /* strncpy does not terminate when the source is longer than the
         * destination. Every other exit from this function terminates; this
         * one did not, which left a caller reading past its own buffer for
         * any default longer than max_len. */
        strncpy(out, default_val, max_len);
        out[max_len - 1] = '\0';
        return ESP_ERR_INVALID_STATE;
    }

    size_t len    = max_len;
    esp_err_t ret = nvs_get_str(_handle, key, out, &len);
    if (ret != ESP_OK) {
        strncpy(out, default_val, max_len);
        out[max_len - 1] = '\0';
    }
    return ret;
}

/* =============================================================================
 * INTEGERS
 * ========================================================================== */

esp_err_t ConfigStore::setU8(const char* key, uint8_t value) {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    esp_err_t ret = nvs_set_u8(_handle, key, value);
    if (ret == ESP_OK) {
        ret = nvs_commit(_handle);
        if (ret == ESP_OK)
            notifyChange(key);
    }
    return ret;
}

uint8_t ConfigStore::getU8(const char* key, uint8_t default_val) {
    uint8_t val = default_val;
    if (_open)
        nvs_get_u8(_handle, key, &val);
    return val;
}

uint8_t ConfigStore::getU8(const char* key, uint8_t default_val, uint8_t min_val, uint8_t max_val) {
    uint8_t val = getU8(key, default_val);
    if (val < min_val || val > max_val) {
        ESP_LOGW(TAG, "\"%s\" = %u out of bounds [%u,%u], using default %u", key, val, min_val,
                 max_val, default_val);
        return default_val;
    }
    return val;
}

esp_err_t ConfigStore::setI8(const char* key, int8_t value) {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    esp_err_t ret = nvs_set_i8(_handle, key, value);
    if (ret == ESP_OK) {
        ret = nvs_commit(_handle);
        if (ret == ESP_OK)
            notifyChange(key);
    }
    return ret;
}

int8_t ConfigStore::getI8(const char* key, int8_t default_val) {
    int8_t val = default_val;
    if (_open)
        nvs_get_i8(_handle, key, &val);
    return val;
}

int8_t ConfigStore::getI8(const char* key, int8_t default_val, int8_t min_val, int8_t max_val) {
    int8_t val = getI8(key, default_val);
    if (val < min_val || val > max_val) {
        ESP_LOGW(TAG, "\"%s\" = %d out of bounds [%d,%d], using default %d", key, val, min_val,
                 max_val, default_val);
        return default_val;
    }
    return val;
}

esp_err_t ConfigStore::setU16(const char* key, uint16_t value) {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    esp_err_t ret = nvs_set_u16(_handle, key, value);
    if (ret == ESP_OK) {
        ret = nvs_commit(_handle);
        if (ret == ESP_OK)
            notifyChange(key);
    }
    return ret;
}

uint16_t ConfigStore::getU16(const char* key, uint16_t default_val) {
    uint16_t val = default_val;
    if (_open)
        nvs_get_u16(_handle, key, &val);
    return val;
}

uint16_t ConfigStore::getU16(const char* key, uint16_t default_val, uint16_t min_val,
                             uint16_t max_val) {
    uint16_t val = getU16(key, default_val);
    if (val < min_val || val > max_val) {
        ESP_LOGW(TAG, "\"%s\" = %u out of bounds [%u,%u], using default %u", key, val, min_val,
                 max_val, default_val);
        return default_val;
    }
    return val;
}

esp_err_t ConfigStore::setI16(const char* key, int16_t value) {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    esp_err_t ret = nvs_set_i16(_handle, key, value);
    if (ret == ESP_OK) {
        ret = nvs_commit(_handle);
        if (ret == ESP_OK)
            notifyChange(key);
    }
    return ret;
}

int16_t ConfigStore::getI16(const char* key, int16_t default_val) {
    int16_t val = default_val;
    if (_open)
        nvs_get_i16(_handle, key, &val);
    return val;
}

int16_t ConfigStore::getI16(const char* key, int16_t default_val, int16_t min_val,
                            int16_t max_val) {
    int16_t val = getI16(key, default_val);
    if (val < min_val || val > max_val) {
        ESP_LOGW(TAG, "\"%s\" = %d out of bounds [%d,%d], using default %d", key, val, min_val,
                 max_val, default_val);
        return default_val;
    }
    return val;
}

esp_err_t ConfigStore::setU32(const char* key, uint32_t value) {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    esp_err_t ret = nvs_set_u32(_handle, key, value);
    if (ret == ESP_OK) {
        ret = nvs_commit(_handle);
        if (ret == ESP_OK)
            notifyChange(key);
    }
    return ret;
}

uint32_t ConfigStore::getU32(const char* key, uint32_t default_val) {
    uint32_t val = default_val;
    if (_open)
        nvs_get_u32(_handle, key, &val);
    return val;
}

uint32_t ConfigStore::getU32(const char* key, uint32_t default_val, uint32_t min_val,
                             uint32_t max_val) {
    uint32_t val = getU32(key, default_val);
    if (val < min_val || val > max_val) {
        ESP_LOGW(TAG, "\"%s\" = %lu out of bounds [%lu,%lu], using default %lu", key,
                 (unsigned long)val, (unsigned long)min_val, (unsigned long)max_val,
                 (unsigned long)default_val);
        return default_val;
    }
    return val;
}

esp_err_t ConfigStore::setI32(const char* key, int32_t value) {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    esp_err_t ret = nvs_set_i32(_handle, key, value);
    if (ret == ESP_OK) {
        ret = nvs_commit(_handle);
        if (ret == ESP_OK)
            notifyChange(key);
    }
    return ret;
}

int32_t ConfigStore::getI32(const char* key, int32_t default_val) {
    int32_t val = default_val;
    if (_open)
        nvs_get_i32(_handle, key, &val);
    return val;
}

int32_t ConfigStore::getI32(const char* key, int32_t default_val, int32_t min_val,
                            int32_t max_val) {
    int32_t val = getI32(key, default_val);
    if (val < min_val || val > max_val) {
        ESP_LOGW(TAG, "\"%s\" = %ld out of bounds [%ld,%ld], using default %ld", key, (long)val,
                 (long)min_val, (long)max_val, (long)default_val);
        return default_val;
    }
    return val;
}

/* =============================================================================
 * BOOL
 * ========================================================================== */

esp_err_t ConfigStore::setBool(const char* key, bool value) {
    return setU8(key, value ? 1 : 0);
}

bool ConfigStore::getBool(const char* key, bool default_val) {
    return getU8(key, default_val ? 1 : 0) != 0;
}

/* =============================================================================
 * FLOAT
 * =============================================================================
 * NVS doesn't support float. We bitcast to uint32_t (same size).
 * This preserves exact IEEE 754 representation.
 * ========================================================================== */

esp_err_t ConfigStore::setFloat(const char* key, float value) {
    uint32_t raw;
    memcpy(&raw, &value, sizeof(raw));
    return setU32(key, raw);
}

float ConfigStore::getFloat(const char* key, float default_val) {
    uint32_t raw;
    memcpy(&raw, &default_val, sizeof(raw));
    raw = getU32(key, raw);
    float result;
    memcpy(&result, &raw, sizeof(result));
    return result;
}

float ConfigStore::getFloat(const char* key, float default_val, float min_val, float max_val) {
    float val = getFloat(key, default_val);
    /* Reject NaN/out-of-range explicitly - a bit-corrupted float can easily
     * decode to NaN, which fails every ordinary comparison silently. */
    if (!(val >= min_val && val <= max_val)) {
        ESP_LOGW(TAG, "\"%s\" out of bounds or NaN, using default", key);
        return default_val;
    }
    return val;
}

/* =============================================================================
 * BLOB
 * ========================================================================== */

esp_err_t ConfigStore::setBlob(const char* key, const void* data, size_t len) {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    esp_err_t ret = nvs_set_blob(_handle, key, data, len);
    if (ret == ESP_OK) {
        ret = nvs_commit(_handle);
        if (ret == ESP_OK)
            notifyChange(key);
    }
    return ret;
}

esp_err_t ConfigStore::getBlob(const char* key, void* out, size_t* len) {
    if (!_open)
        return ESP_ERR_INVALID_STATE;
    return nvs_get_blob(_handle, key, out, len);
}

/* =============================================================================
 * CALLBACK
 * ========================================================================== */

void ConfigStore::setChangeCallback(ConfigChangeCb cb) {
    _change_cb = cb;
}

void ConfigStore::notifyChange(const char* key) {
    if (_change_cb)
        _change_cb(key);
}
