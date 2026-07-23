#pragma once
/* Host-test stub of esp_mac.h — returns a fixed, recognizable test MAC. */
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    ESP_MAC_WIFI_STA,
    ESP_MAC_WIFI_SOFTAP,
    ESP_MAC_BT,
    ESP_MAC_ETH,
} esp_mac_type_t;

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t esp_read_mac(uint8_t* mac, esp_mac_type_t type);
#ifdef __cplusplus
}
#endif
