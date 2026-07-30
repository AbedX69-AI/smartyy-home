/**
 * @file debug_dashboard.h
 * @brief Real-time debug dashboard over WebSocket for ESP32.
 *
 * @warning DEVELOPMENT ONLY. NEVER SHIP THIS ENABLED.
 * There is no authentication of any kind. Anyone who can reach the device's
 * IP can read every exposed variable, write every exposed variable, and call
 * every exposed function. On a device that drives a relay or a door strike
 * that is remote physical control with no credential.
 *
 * No firmware in devices/ includes it, and none should. It is kept for bench
 * work: flash it on a board on your own desk, tune, then remove it before the
 * board goes anywhere. See docs/SECURITY-HARDENING.md.
 *
 * @details
 * This component provides a web-based dashboard for real-time parameter
 * tuning and monitoring WITHOUT reflashing. Flash once, then iterate
 * forever from your browser.
 *
 * Features:
 * - Expose any variable (int, float, bool, string) with one line
 * - Expose any function as a callable button
 * - Auto-generated web UI with sliders, inputs, toggles
 * - Real-time updates via WebSocket (no page refresh)
 * - Optional NVS persistence (save tuned values)
 * - Works on any ESP32 with WiFi
 *
 * @par Quick Start
 * @code
 * #include "debug_dashboard.h"
 * 
 * int brightness = 50;
 * float frequency = 1000.0f;
 * bool ledOn = false;
 * 
 * void beep() {
 *     buzzer.tone(frequency, 100, 50);
 * }
 * 
 * void setup() {
 *     WiFi.begin("ssid", "pass");
 *     
 *     DebugDashboard& dash = DebugDashboard::instance();
 *     
 *     // Expose variables - these become sliders/inputs in the UI
 *     dash.addInt("brightness", &brightness, 0, 100);
 *     dash.addFloat("frequency", &frequency, 20.0f, 20000.0f);
 *     dash.addBool("ledOn", &ledOn);
 *     
 *     // Expose functions - these become buttons
 *     dash.addAction("Beep!", beep);
 *     dash.addAction("Reboot", []() { ESP.restart(); });
 *     
 *     dash.begin();  // Starts on port 80
 *     
 *     Serial.printf("Dashboard: http://%s\n", WiFi.localIP().toString().c_str());
 * }
 * 
 * void loop() {
 *     dash.loop();  // Handle WebSocket events
 *     
 *     // Use your variables normally - they update in real-time!
 *     analogWrite(LED_PIN, brightness);
 * }
 * @endcode
 *
 * @note
 * Maximum 32 variables and 16 actions by default. Adjust MAX_* defines if needed.
 */

/*
 * =============================================================================
 * BEGINNER'S GUIDE: HOW THIS WORKS
 * =============================================================================
 * 
 * THE PROBLEM:
 *     You want to tune a value (brightness, frequency, timing, etc.)
 *     Normally: change code → compile → upload → test → repeat
 *     With 2-minute compile times, this is painful!
 * 
 * THE SOLUTION:
 *     Flash ONCE with this dashboard, then:
 *     1. Open browser to http://<esp32-ip>
 *     2. Move sliders, click buttons
 *     3. See changes INSTANTLY on the device
 *     4. When happy, note the values and hardcode them
 * 
 * =============================================================================
 * HOW IT WORKS INTERNALLY
 * =============================================================================
 * 
 *     ┌─────────────────┐         WebSocket         ┌─────────────────┐
 *     │     BROWSER     │ ◄─────────────────────────►     ESP32       │
 *     │                 │                           │                 │
 *     │  [Slider: 75]   │ ──► {"set":"brightness",  │  brightness=75  │
 *     │                 │      "value":75}          │                 │
 *     │                 │                           │                 │
 *     │  [Button:Beep]  │ ──► {"action":"beep"}     │  buzzer.tone()  │
 *     │                 │                           │                 │
 *     │  freq: 1200     │ ◄── {"brightness":75,     │  (sends state)  │
 *     │                 │      "frequency":1200}    │                 │
 *     └─────────────────┘                           └─────────────────┘
 * 
 * The ESP32 serves:
 *   1. HTML/CSS/JS page (the dashboard UI)
 *   2. WebSocket endpoint for real-time communication
 * 
 * =============================================================================
 * VARIABLE TYPES
 * =============================================================================
 * 
 * addInt(name, ptr, min, max)     → Slider (integers)
 * addFloat(name, ptr, min, max)   → Slider (decimals)
 * addBool(name, ptr)              → Toggle switch
 * addString(name, ptr, maxLen)    → Text input
 * addAction(name, callback)       → Button
 * addReadOnly(name, valueFunc)    → Display only (for sensors, etc.)
 * 
 * =============================================================================
 * PERSISTENCE (OPTIONAL)
 * =============================================================================
 * 
 * dash.enablePersistence("my_app");  // NVS namespace
 * dash.saveAll();                    // Save current values
 * dash.loadAll();                    // Load saved values
 * 
 * Or auto-save when values change:
 * dash.setAutoSave(true);
 * 
 * =============================================================================
 */

#pragma once

#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <nvs_flash.h>
#include <nvs.h>
#include <functional>
#include <esp_log.h>

/* ═══════════════════════════════════════════════════════════════════════════
 * CONFIGURATION
 * ═══════════════════════════════════════════════════════════════════════════ */

#define DASH_MAX_VARIABLES      32   // Max tunable variables
#define DASH_MAX_ACTIONS        16   // Max callable functions
#define DASH_MAX_NAME_LEN       24   // Max variable name length
#define DASH_MAX_STRING_LEN     64   // Max string variable length
#define DASH_UPDATE_INTERVAL_MS 100  // How often to push state to clients

/* ═══════════════════════════════════════════════════════════════════════════
 * TYPES
 * ═══════════════════════════════════════════════════════════════════════════ */

enum class VarType { INT, FLOAT, BOOL, STRING, READ_ONLY };

struct DashVariable {
    char name[DASH_MAX_NAME_LEN];
    VarType type;
    void* ptr;  // Pointer to the actual variable
    float minVal;
    float maxVal;
    std::function<String()> readFunc;  // For READ_ONLY type
    bool active;
};

struct DashAction {
    char name[DASH_MAX_NAME_LEN];
    std::function<void()> callback;
    bool active;
};

/* ═══════════════════════════════════════════════════════════════════════════
 * DEBUG DASHBOARD CLASS
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @class DebugDashboard
 * @brief Real-time web dashboard for parameter tuning.
 */
class DebugDashboard {
public:
    /**
     * @brief Get singleton instance.
     */
    static DebugDashboard& instance();

    /**
     * @brief Start the dashboard server.
     * @param port HTTP port (default 80).
     * @return true if started successfully.
     */
    bool begin(uint16_t port = 80);

    /**
     * @brief Must be called in loop() to handle WebSocket events.
     */
    void loop();

    /**
     * @brief Stop the dashboard.
     */
    void stop();

    /* ─────────────────────────────────────────────────────────────────────────
     * ADD VARIABLES
     * ───────────────────────────────────────────────────────────────────────── */

    /**
     * @brief Add an integer variable (shows as slider).
     * @param name Display name in UI.
     * @param ptr Pointer to the variable.
     * @param minVal Minimum slider value.
     * @param maxVal Maximum slider value.
     */
    void addInt(const char* name, int* ptr, int minVal = 0, int maxVal = 100);

    /**
     * @brief Add a float variable (shows as slider).
     */
    void addFloat(const char* name, float* ptr, float minVal = 0.0f, float maxVal = 100.0f);

    /**
     * @brief Add a boolean variable (shows as toggle).
     */
    void addBool(const char* name, bool* ptr);

    /**
     * @brief Add a string variable (shows as text input).
     * @param maxLen Maximum string length (default 64).
     */
    void addString(const char* name, char* ptr, size_t maxLen = DASH_MAX_STRING_LEN);

    /**
     * @brief Add a read-only value (shows current value, not editable).
     * @param valueFunc Function that returns current value as string.
     * 
     * @par Example
     * @code
     * dash.addReadOnly("Temperature", []() { 
     *     return String(readTemp()) + " °C"; 
     * });
     * @endcode
     */
    void addReadOnly(const char* name, std::function<String()> valueFunc);

    /* ─────────────────────────────────────────────────────────────────────────
     * ADD ACTIONS (BUTTONS)
     * ───────────────────────────────────────────────────────────────────────── */

    /**
     * @brief Add a callable action (shows as button).
     * @param name Button label.
     * @param callback Function to call when clicked.
     */
    void addAction(const char* name, std::function<void()> callback);

    /* ─────────────────────────────────────────────────────────────────────────
     * PERSISTENCE
     * ───────────────────────────────────────────────────────────────────────── */

    /**
     * @brief Enable NVS persistence.
     * @param nvsNamespace NVS namespace (max 15 chars).
     */
    void enablePersistence(const char* nvsNamespace);

    /**
     * @brief Save all variables to NVS.
     */
    void saveAll();

    /**
     * @brief Load all variables from NVS.
     */
    void loadAll();

    /**
     * @brief Enable/disable auto-save on value change.
     */
    void setAutoSave(bool enabled);

    /* ─────────────────────────────────────────────────────────────────────────
     * UTILITY
     * ───────────────────────────────────────────────────────────────────────── */

    /**
     * @brief Force send current state to all clients.
     */
    void broadcastState();

    /**
     * @brief Get the dashboard URL.
     */
    String getURL();

    /**
     * @brief Check if any clients are connected.
     */
    bool hasClients();

private:
    DebugDashboard();
    ~DebugDashboard();

    // Prevent copying
    DebugDashboard(const DebugDashboard&)            = delete;
    DebugDashboard& operator=(const DebugDashboard&) = delete;

    // Servers
    WebServer* _http_server;
    WebSocketsServer* _ws_server;
    uint16_t _port;
    bool _running;

    // Variables and actions
    DashVariable _vars[DASH_MAX_VARIABLES];
    DashAction _actions[DASH_MAX_ACTIONS];
    uint8_t _var_count;
    uint8_t _action_count;

    // Persistence
    bool _persist_enabled;
    char _nvs_namespace[16];
    bool _auto_save;
    nvs_handle_t _nvs_handle;

    // Timing
    unsigned long _last_broadcast;

    // Internal methods
    void handleRoot();
    void handleWebSocket(uint8_t num, WStype_t type, uint8_t* payload, size_t length);
    String buildHTML();
    String buildStateJSON();
    void processCommand(const char* json);
    void setValue(const char* name, const char* value);
    void callAction(const char* name);
    DashVariable* findVar(const char* name);
    void saveSingleVar(DashVariable* var);
};
