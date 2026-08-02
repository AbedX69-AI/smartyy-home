/*
 * Host-test stub for ESP-IDF's NVS API.
 *
 * WHY
 * ---
 * config_store.cpp is thin over NVS, but the part worth testing — the
 * bounds-checked getters, which exist because a corrupt stored value once
 * reached GPIO maths — sits on top of it and cannot be reached without an NVS
 * to read from.
 *
 * This is an in-memory namespace map with the error codes that matter:
 * ESP_ERR_NVS_NOT_FOUND for a missing key, and ESP_ERR_NVS_INVALID_LENGTH for
 * a string or blob that will not fit. Getting those right is the point — the
 * code under test branches on them.
 *
 * Deliberately NOT a faithful NVS: no wear levelling, no page management, no
 * partition handling. Those are Espressif's to be correct about.
 */
#ifndef NVS_H_STUB
#define NVS_H_STUB

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t nvs_handle_t;

typedef enum {
    NVS_READONLY  = 0,
    NVS_READWRITE = 1,
} nvs_open_mode_t;

#ifndef ESP_ERR_NVS_BASE
#define ESP_ERR_NVS_BASE 0x1100
#endif
#define ESP_ERR_NVS_NOT_FOUND      (ESP_ERR_NVS_BASE + 0x02)
#define ESP_ERR_NVS_INVALID_LENGTH (ESP_ERR_NVS_BASE + 0x0E)

esp_err_t nvs_open(const char* name, nvs_open_mode_t mode, nvs_handle_t* out);
void nvs_close(nvs_handle_t handle);
esp_err_t nvs_commit(nvs_handle_t handle);
esp_err_t nvs_erase_all(nvs_handle_t handle);
esp_err_t nvs_erase_key(nvs_handle_t handle, const char* key);

esp_err_t nvs_set_u8(nvs_handle_t h, const char* key, uint8_t v);
esp_err_t nvs_get_u8(nvs_handle_t h, const char* key, uint8_t* out);
esp_err_t nvs_set_i8(nvs_handle_t h, const char* key, int8_t v);
esp_err_t nvs_get_i8(nvs_handle_t h, const char* key, int8_t* out);
esp_err_t nvs_set_u16(nvs_handle_t h, const char* key, uint16_t v);
esp_err_t nvs_get_u16(nvs_handle_t h, const char* key, uint16_t* out);
esp_err_t nvs_set_i16(nvs_handle_t h, const char* key, int16_t v);
esp_err_t nvs_get_i16(nvs_handle_t h, const char* key, int16_t* out);
esp_err_t nvs_set_u32(nvs_handle_t h, const char* key, uint32_t v);
esp_err_t nvs_get_u32(nvs_handle_t h, const char* key, uint32_t* out);
esp_err_t nvs_set_i32(nvs_handle_t h, const char* key, int32_t v);
esp_err_t nvs_get_i32(nvs_handle_t h, const char* key, int32_t* out);

esp_err_t nvs_set_str(nvs_handle_t h, const char* key, const char* value);
esp_err_t nvs_get_str(nvs_handle_t h, const char* key, char* out, size_t* len);
esp_err_t nvs_set_blob(nvs_handle_t h, const char* key, const void* value, size_t len);
esp_err_t nvs_get_blob(nvs_handle_t h, const char* key, void* out, size_t* len);

/* ─── Test-only controls ────────────────────────────────────────────────── */

/** @brief Wipe every namespace. Call between tests. */
void nvs_stub_reset(void);

/** @brief Plant a raw value, to simulate a corrupt or stale stored entry. */
void nvs_stub_plant_u8(const char* key, uint8_t v);
void nvs_stub_plant_u32(const char* key, uint32_t v);

#ifdef __cplusplus
}
#endif

#endif /* NVS_H_STUB */
