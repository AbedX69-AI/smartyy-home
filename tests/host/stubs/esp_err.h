#pragma once
/* Host-test stub of esp_err.h — just the codes the ecosystem components use. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

typedef int esp_err_t;

#define ESP_OK                  0
#define ESP_FAIL               -1
#define ESP_ERR_NO_MEM          0x101
#define ESP_ERR_INVALID_ARG     0x102
#define ESP_ERR_INVALID_STATE   0x103
#define ESP_ERR_INVALID_SIZE    0x104
#define ESP_ERR_NOT_FOUND       0x105
#define ESP_ERR_NOT_SUPPORTED   0x106
#define ESP_ERR_TIMEOUT         0x107
#define ESP_ERR_INVALID_CRC     0x108
#define ESP_ERR_INVALID_MAC     0x109

#ifdef __cplusplus
extern "C" {
#endif
const char* esp_err_to_name(esp_err_t code);
#ifdef __cplusplus
}

/* Host stub: abort on an unexpected error, like the real macro. Tests that
 * want to exercise a failure path must arrange for the call to succeed or
 * check the code themselves rather than relying on this. */
#ifndef ESP_ERROR_CHECK
#define ESP_ERROR_CHECK(x)                                                     \
    do {                                                                       \
        esp_err_t _rc = (x);                                                   \
        if (_rc != ESP_OK) {                                                   \
            fprintf(stderr, "ESP_ERROR_CHECK failed: 0x%x at %s:%d\n", _rc,    \
                    __FILE__, __LINE__);                                       \
            abort();                                                           \
        }                                                                      \
    } while (0)
#endif

#endif
