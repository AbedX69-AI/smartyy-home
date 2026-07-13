/*
 * =============================================================================
 * FILE:        provision_portal.h
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * LICENSE:     MIT
 * =============================================================================
 * 
 * Provision Portal — Phone-based device setup via captive portal.
 * 
 * When a new device boots and isn't configured yet, it:
 *   1. Creates a WiFi AP named "SmartHome-XXXX" (last 4 hex of MAC)
 *   2. Runs a captive portal web server
 *   3. User connects phone → auto-redirected to config page
 *   4. User enters: device name, room (optional)
 *   5. Device saves to NVS, reboots into normal mode
 * 
 * =============================================================================
 * 
 *     Phone                        ESP32 Device
 *     ┌──────────┐                ┌──────────────────┐
 *     │          │── connect ───→│ WiFi AP:          │
 *     │ Settings │  WiFi         │ "SmartHome-A2F3"  │
 *     │          │                │ (no password)     │
 *     └──────────┘                └──────────────────┘
 *          │                              │
 *          │    auto-redirect             │
 *          │   (captive portal)           │
 *          ↓                              ↓
 *     ┌──────────────────────────────────────────┐
 *     │  http://192.168.4.1                      │
 *     │                                          │
 *     │   Configure Your Device                  │
 *     │                                          │
 *     │   Type: Light                            │
 *     │   MAC:  AA:BB:CC:DD:A2:F3               │
 *     │                                          │
 *     │   Name: [Kitchen Light          ]        │
 *     │   Room: [Kitchen                ]        │
 *     │                                          │
 *     │         [Save & Reboot]                  │
 *     │                                          │
 *     └──────────────────────────────────────────┘
 * 
 * CAPTIVE PORTAL TRICK:
 * ~~~~~~~~~~~~~~~~~~~~~
 * When a phone connects to a WiFi network, it tests internet
 * connectivity by hitting specific URLs:
 *   - Apple:   captive.apple.com
 *   - Android: connectivitycheck.gstatic.com
 *   - Windows: www.msftconnecttest.com
 * 
 * We intercept ALL HTTP requests and redirect to 192.168.4.1.
 * The phone sees "no internet" and auto-opens the portal page.
 * 
 * =============================================================================
 * USAGE (on any device firmware)
 * =============================================================================
 * 
 *     ProvisionPortal& portal = ProvisionPortal::instance();
 * 
 *     if (portal.needsProvisioning()) {
 *         // Not configured yet — start captive portal
 *         portal.begin(DeviceRole::LIGHT);
 *         // Blocks until user submits config, then reboots
 *     } else {
 *         // Already configured — normal operation
 *         portal.getDeviceName(name, sizeof(name));
 *     }
 * 
 * =============================================================================
 */

#ifndef PROVISION_PORTAL_H
#define PROVISION_PORTAL_H

#include <cstdint>
#include "esp_err.h"
#include "esp_http_server.h"
#include "device_registry.h"
#include "config_store.h"

class ProvisionPortal {
public:
    static ProvisionPortal& instance();
    ProvisionPortal(const ProvisionPortal&) = delete;
    ProvisionPortal& operator=(const ProvisionPortal&) = delete;

    /** @brief Check if device needs provisioning (not configured) */
    bool needsProvisioning();

    /**
     * @brief Start captive portal.
     * Creates WiFi AP, starts HTTP server, blocks until configured.
     * After user submits form, saves to NVS and reboots.
     * 
     * @param role  Device role (shown on config page)
     */
    esp_err_t begin(DeviceRole role);

    /** @brief Get configured device name from NVS */
    esp_err_t getDeviceName(char* out, size_t max_len);

    /** @brief Get configured room name from NVS */
    esp_err_t getRoomName(char* out, size_t max_len);

    /** @brief Mark as unconfigured (for factory reset) */
    void resetProvisioning();

private:
    ProvisionPortal();
    ~ProvisionPortal() = default;

    void startAP();
    void startHTTP();

    static esp_err_t handleRoot(httpd_req_t* req);
    static esp_err_t handleSubmit(httpd_req_t* req);
    static esp_err_t handleCaptiveRedirect(httpd_req_t* req);

    httpd_handle_t  _server;
    DeviceRole      _role;
    uint8_t         _mac[6];
    volatile bool   _configured;
};

#endif // PROVISION_PORTAL_H
