#pragma once
/*
 * Host-test stub of components/system/config_store/config_store.h.
 *
 * Backed by an in-memory map instead of NVS. Only the surface that
 * device_identity.cpp actually touches is implemented — adding more is
 * cheap, but an unimplemented method should fail to link loudly rather than
 * silently return a default and make a test pass for the wrong reason.
 *
 * test_config_reset() clears the store between test cases.
 */
#include <cstdint>
#include <cstddef>

#include "esp_err.h"

#define CONFIG_NAMESPACE_DEFAULT "smarthome"

class ConfigStore {
public:
    static ConfigStore& instance();

    esp_err_t begin(const char* ns = CONFIG_NAMESPACE_DEFAULT);
    bool      isOpen() const;
    esp_err_t commit();
    esp_err_t eraseKey(const char* key);
    esp_err_t eraseAll();
    bool      exists(const char* key);

    esp_err_t setString(const char* key, const char* value);
    esp_err_t getString(const char* key, char* out, size_t max_len,
                        const char* default_val = "");

    esp_err_t setU8(const char* key, uint8_t value);
    uint8_t   getU8(const char* key, uint8_t default_val = 0);
    uint8_t   getU8(const char* key, uint8_t default_val,
                    uint8_t min_val, uint8_t max_val);

    esp_err_t setU16(const char* key, uint16_t value);
    uint16_t  getU16(const char* key, uint16_t default_val = 0);
    uint16_t  getU16(const char* key, uint16_t default_val,
                     uint16_t min_val, uint16_t max_val);

    esp_err_t setU32(const char* key, uint32_t value);
    uint32_t  getU32(const char* key, uint32_t default_val = 0);

    esp_err_t setBlob(const char* key, const void* data, size_t len);
    esp_err_t getBlob(const char* key, void* out, size_t* len);

    esp_err_t setBool(const char* key, bool value);
    bool      getBool(const char* key, bool default_val = false);

private:
    ConfigStore() = default;
};

/** Wipe the in-memory store. Call from a test's setUp(). */
void test_config_reset();
