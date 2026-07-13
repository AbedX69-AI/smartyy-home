/*
 * =============================================================================
 * FILE:        web_api.h
 * DESCRIPTION: REST API for the web dashboard.
 * =============================================================================
 * 
 * Provides HTTP endpoints that the dashboard JavaScript calls:
 * 
 *   GET  /           → serves dashboard HTML
 *   GET  /api/devices → JSON array of all known devices
 *   GET  /api/light   → current light state
 *   POST /api/light   → send light commands
 *   GET  /api/sensor  → latest sensor readings
 *   POST /api/garage  → send garage commands
 * 
 * The web server runs on WiFi AP mode. Users connect to the
 * controller's WiFi network and open http://192.168.4.1
 * 
 * =============================================================================
 */

#ifndef WEB_API_H
#define WEB_API_H

#include "esp_err.h"
#include "esp_http_server.h"
#include "device_registry.h"
#include "message_protocol.h"

/* External state references (set by main.cpp) */
extern bool     cached_light_on;
extern uint8_t  cached_light_level;
extern float    cached_temp;
extern float    cached_humidity;

/**
 * @brief Start WiFi AP + HTTP server with REST API.
 * 
 * @param ssid      AP network name (e.g., "SmartHome")
 * @param password  AP password (min 8 chars, or "" for open)
 * @return ESP_OK on success
 */
esp_err_t web_api_start(const char* ssid, const char* password);

/** @brief Stop the HTTP server */
void web_api_stop();

#endif // WEB_API_H
