/*
 * In-memory NVS for host tests. See stubs/nvs.h for what it is and is not.
 */
#include "nvs.h"
#include "nvs_flash.h"

#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

/* One flat store: the real thing is per-namespace, but config_store opens
 * exactly one namespace, so a second level would be scaffolding for nothing. */
std::map<std::string, std::vector<uint8_t>>& store() {
    static std::map<std::string, std::vector<uint8_t>> s;
    return s;
}

esp_err_t put(const char* key, const void* data, size_t len) {
    if (!key) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint8_t* p = static_cast<const uint8_t*>(data);
    store()[key].assign(p, p + len);
    return ESP_OK;
}

/** Fixed-width read. A size mismatch is a wrong-type read, which NVS reports
 *  as not-found rather than handing back reinterpreted bytes. */
esp_err_t get_fixed(const char* key, void* out, size_t len) {
    if (!key || !out) {
        return ESP_ERR_INVALID_ARG;
    }
    auto it = store().find(key);
    if (it == store().end()) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (it->second.size() != len) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    memcpy(out, it->second.data(), len);
    return ESP_OK;
}

}  // namespace

extern "C" {

esp_err_t nvs_flash_init(void) {
    return ESP_OK;
}
esp_err_t nvs_flash_erase(void) {
    store().clear();
    return ESP_OK;
}

esp_err_t nvs_open(const char* name, nvs_open_mode_t mode, nvs_handle_t* out) {
    (void)name;
    (void)mode;
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = 1;
    return ESP_OK;
}

void nvs_close(nvs_handle_t) {}
esp_err_t nvs_commit(nvs_handle_t) {
    return ESP_OK;
}
esp_err_t nvs_erase_all(nvs_handle_t) {
    store().clear();
    return ESP_OK;
}

esp_err_t nvs_erase_key(nvs_handle_t, const char* key) {
    if (!key) {
        return ESP_ERR_INVALID_ARG;
    }
    return store().erase(key) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}

#define FIXED(SUFFIX, TYPE)                                              \
    esp_err_t nvs_set_##SUFFIX(nvs_handle_t, const char* k, TYPE v) {    \
        return put(k, &v, sizeof(v));                                    \
    }                                                                    \
    esp_err_t nvs_get_##SUFFIX(nvs_handle_t, const char* k, TYPE* out) { \
        return get_fixed(k, out, sizeof(TYPE));                          \
    }

FIXED(u8, uint8_t)
FIXED(i8, int8_t)
FIXED(u16, uint16_t)
FIXED(i16, int16_t)
FIXED(u32, uint32_t)
FIXED(i32, int32_t)
#undef FIXED

esp_err_t nvs_set_str(nvs_handle_t, const char* key, const char* value) {
    if (!value) {
        return ESP_ERR_INVALID_ARG;
    }
    return put(key, value, strlen(value) + 1); /* NVS stores the terminator */
}

esp_err_t nvs_get_str(nvs_handle_t, const char* key, char* out, size_t* len) {
    if (!key || !len) {
        return ESP_ERR_INVALID_ARG;
    }
    auto it = store().find(key);
    if (it == store().end()) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    const size_t needed = it->second.size();
    if (!out) {
        *len = needed; /* size query */
        return ESP_OK;
    }
    if (*len < needed) {
        *len = needed;
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    memcpy(out, it->second.data(), needed);
    *len = needed;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t, const char* key, const void* value, size_t len) {
    return put(key, value, len);
}

esp_err_t nvs_get_blob(nvs_handle_t, const char* key, void* out, size_t* len) {
    if (!key || !len) {
        return ESP_ERR_INVALID_ARG;
    }
    auto it = store().find(key);
    if (it == store().end()) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    const size_t needed = it->second.size();
    if (!out) {
        *len = needed;
        return ESP_OK;
    }
    if (*len < needed) {
        *len = needed;
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    memcpy(out, it->second.data(), needed);
    *len = needed;
    return ESP_OK;
}

/* ─── Test-only ─────────────────────────────────────────────────────────── */

void nvs_stub_reset(void) {
    store().clear();
}

void nvs_stub_plant_u8(const char* key, uint8_t v) {
    put(key, &v, sizeof(v));
}
void nvs_stub_plant_u32(const char* key, uint32_t v) {
    put(key, &v, sizeof(v));
}

}  // extern "C"
