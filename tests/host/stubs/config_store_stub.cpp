/*
 * Host-test stub implementation of ConfigStore — an in-memory stand-in for NVS.
 *
 * Values are kept as strings in a map and converted on read, which keeps the
 * stub to one container and makes a wrong-type read fail the same way NVS
 * would (returns the default).
 */
#include "config_store.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

std::map<std::string, std::string>& store() {
    static std::map<std::string, std::string> s;
    return s;
}

std::map<std::string, std::vector<uint8_t>>& blobs() {
    static std::map<std::string, std::vector<uint8_t>> b;
    return b;
}

bool& openFlag() {
    static bool open = false;
    return open;
}

/** Read a key as an unsigned long, or fall back to @p def. */
unsigned long getUL(const char* key, unsigned long def) {
    auto it = store().find(key);
    if (it == store().end()) {
        return def;
    }
    char* end = nullptr;
    const unsigned long v = std::strtoul(it->second.c_str(), &end, 10);
    if (end == it->second.c_str()) {
        return def;   /* not a number — behave like a type mismatch in NVS */
    }
    return v;
}

void putUL(const char* key, unsigned long v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%lu", v);
    store()[key] = buf;
}

}  // namespace

void test_config_reset() {
    store().clear();
    blobs().clear();
    openFlag() = false;
}

ConfigStore& ConfigStore::instance() {
    static ConfigStore inst;
    return inst;
}

esp_err_t ConfigStore::begin(const char* ns) {
    (void)ns;
    openFlag() = true;
    return ESP_OK;
}

bool ConfigStore::isOpen() const { return openFlag(); }

esp_err_t ConfigStore::commit() { return ESP_OK; }

esp_err_t ConfigStore::eraseKey(const char* key) {
    const bool a = store().erase(key) > 0;
    const bool b = blobs().erase(key) > 0;
    return (a || b) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t ConfigStore::eraseAll() {
    store().clear();
    blobs().clear();
    return ESP_OK;
}

bool ConfigStore::exists(const char* key) {
    return store().find(key) != store().end();
}

esp_err_t ConfigStore::setString(const char* key, const char* value) {
    if (key == nullptr || value == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    store()[key] = value;
    return ESP_OK;
}

esp_err_t ConfigStore::getString(const char* key, char* out, size_t max_len,
                                 const char* default_val) {
    if (out == nullptr || max_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    auto it = store().find(key);
    const char* src = (it != store().end()) ? it->second.c_str() : default_val;
    std::strncpy(out, src, max_len - 1);
    out[max_len - 1] = '\0';
    return (it != store().end()) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t ConfigStore::setU8(const char* key, uint8_t value) {
    putUL(key, value);
    return ESP_OK;
}

uint8_t ConfigStore::getU8(const char* key, uint8_t default_val) {
    return static_cast<uint8_t>(getUL(key, default_val));
}

uint8_t ConfigStore::getU8(const char* key, uint8_t default_val,
                           uint8_t min_val, uint8_t max_val) {
    const unsigned long v = getUL(key, default_val);
    if (v < min_val || v > max_val) {
        return default_val;
    }
    return static_cast<uint8_t>(v);
}

esp_err_t ConfigStore::setU16(const char* key, uint16_t value) {
    putUL(key, value);
    return ESP_OK;
}

uint16_t ConfigStore::getU16(const char* key, uint16_t default_val) {
    return static_cast<uint16_t>(getUL(key, default_val));
}

uint16_t ConfigStore::getU16(const char* key, uint16_t default_val,
                             uint16_t min_val, uint16_t max_val) {
    const unsigned long v = getUL(key, default_val);
    if (v < min_val || v > max_val) {
        return default_val;
    }
    return static_cast<uint16_t>(v);
}

esp_err_t ConfigStore::setU32(const char* key, uint32_t value) {
    putUL(key, value);
    return ESP_OK;
}

uint32_t ConfigStore::getU32(const char* key, uint32_t default_val) {
    return static_cast<uint32_t>(getUL(key, default_val));
}

esp_err_t ConfigStore::setBlob(const char* key, const void* data, size_t len) {
    if (key == nullptr || (data == nullptr && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    blobs()[key].assign(static_cast<const uint8_t*>(data),
                        static_cast<const uint8_t*>(data) + len);
    return ESP_OK;
}

esp_err_t ConfigStore::getBlob(const char* key, void* out, size_t* len) {
    if (key == nullptr || out == nullptr || len == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    auto it = blobs().find(key);
    if (it == blobs().end()) {
        *len = 0;
        return ESP_ERR_NOT_FOUND;
    }
    /* Mirrors NVS: copies at most *len bytes and reports how many landed. */
    const size_t n = (it->second.size() < *len) ? it->second.size() : *len;
    std::memcpy(out, it->second.data(), n);
    *len = n;
    return ESP_OK;
}

esp_err_t ConfigStore::setBool(const char* key, bool value) {
    putUL(key, value ? 1u : 0u);
    return ESP_OK;
}

bool ConfigStore::getBool(const char* key, bool default_val) {
    return getUL(key, default_val ? 1u : 0u) != 0;
}
