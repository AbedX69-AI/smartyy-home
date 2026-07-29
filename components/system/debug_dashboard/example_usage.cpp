/**
 * @file example_usage.cpp
 * @brief Example of using DebugDashboard for real-time parameter tuning.
 * 
 * This example shows how to expose buzzer parameters for live tuning.
 * Flash once, then adjust everything from your browser!
 */

#include <Arduino.h>
#include <WiFi.h>
#include "debug_dashboard.h"
#include "buzzer.h"  // Your buzzer component

/* ═══════════════════════════════════════════════════════════════════════════
 * TUNABLE PARAMETERS
 * ═══════════════════════════════════════════════════════════════════════════
 * 
 * These will appear as sliders/toggles in the dashboard.
 * Adjust them in real-time without reflashing!
 */

// Buzzer parameters
int beepFrequency = 2000;       // Hz
int beepDuration = 80;          // ms
int beepVolume = 50;            // %

// Sweep parameters
int sweepStartHz = 500;
int sweepEndHz = 3000;
int sweepDuration = 200;

// LED parameters (example)
int ledBrightness = 50;
bool ledEnabled = true;

// WiFi credentials
const char* WIFI_SSID = "YOUR_SSID";
const char* WIFI_PASS = "YOUR_PASSWORD";

// Hardware
Buzzer buzzer(GPIO_NUM_25);
#define LED_PIN 2


/* ═══════════════════════════════════════════════════════════════════════════
 * ACTION CALLBACKS
 * ═══════════════════════════════════════════════════════════════════════════
 * 
 * These become buttons in the dashboard.
 */

void playBeep() {
    buzzer.tone(beepFrequency, beepDuration, beepVolume);
}

void playSweep() {
    buzzer.sweepLog(sweepStartHz, sweepEndHz, sweepDuration, beepVolume, 10);
}

void playChirp() {
    buzzer.chirp();
}

void playSuccess() {
    buzzer.success();
}

void playError() {
    buzzer.error();
}

void printCurrentValues() {
    Serial.println("\n═══════════════════════════════════════");
    Serial.println("Current tuned values (copy to your code):");
    Serial.println("═══════════════════════════════════════");
    Serial.printf("int beepFrequency = %d;\n", beepFrequency);
    Serial.printf("int beepDuration = %d;\n", beepDuration);
    Serial.printf("int beepVolume = %d;\n", beepVolume);
    Serial.printf("int sweepStartHz = %d;\n", sweepStartHz);
    Serial.printf("int sweepEndHz = %d;\n", sweepEndHz);
    Serial.printf("int sweepDuration = %d;\n", sweepDuration);
    Serial.println("═══════════════════════════════════════\n");
}


/* ═══════════════════════════════════════════════════════════════════════════
 * SETUP
 * ═══════════════════════════════════════════════════════════════════════════ */

void setup() {
    Serial.begin(115200);
    Serial.println("\n\n🚀 Debug Dashboard Example\n");
    
    // Initialize hardware
    buzzer.init();
    pinMode(LED_PIN, OUTPUT);
    
    // Connect to WiFi
    Serial.printf("Connecting to %s...", WIFI_SSID);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");
    }
    Serial.printf(" Connected!\nIP: %s\n\n", WiFi.localIP().toString().c_str());
    
    
    /* ─────────────────────────────────────────────────────────────────────────
     * CONFIGURE DASHBOARD
     * ───────────────────────────────────────────────────────────────────────── */
    
    DebugDashboard& dash = DebugDashboard::instance();
    
    // Add tunable variables (these become sliders)
    dash.addInt("Beep Freq (Hz)",    &beepFrequency,  100, 8000);
    dash.addInt("Beep Duration (ms)", &beepDuration,   10, 1000);
    dash.addInt("Beep Volume (%)",   &beepVolume,      0, 100);
    
    dash.addInt("Sweep Start (Hz)",  &sweepStartHz,   100, 5000);
    dash.addInt("Sweep End (Hz)",    &sweepEndHz,     100, 10000);
    dash.addInt("Sweep Duration",    &sweepDuration,   50, 2000);
    
    dash.addInt("LED Brightness",    &ledBrightness,    0, 255);
    dash.addBool("LED Enabled",      &ledEnabled);
    
    // Add read-only monitors
    dash.addReadOnly("WiFi RSSI", []() {
        return String(WiFi.RSSI()) + " dBm";
    });
    
    dash.addReadOnly("Uptime", []() {
        unsigned long s = millis() / 1000;
        return String(s / 60) + "m " + String(s % 60) + "s";
    });
    
    dash.addReadOnly("Free Heap", []() {
        return String(ESP.getFreeHeap() / 1024) + " KB";
    });
    
    // Add action buttons
    dash.addAction("▶ Beep",     playBeep);
    dash.addAction("〰 Sweep",    playSweep);
    dash.addAction("🐦 Chirp",   playChirp);
    dash.addAction("✓ Success",  playSuccess);
    dash.addAction("✗ Error",    playError);
    dash.addAction("📋 Print Values", printCurrentValues);
    dash.addAction("🔄 Reboot",  []() { ESP.restart(); });
    
    // Optional: Enable persistence (saves values to flash)
    // dash.enablePersistence("buzzer_tune");
    // dash.loadAll();  // Load previously saved values
    // dash.setAutoSave(true);  // Auto-save on every change
    
    // Start the dashboard
    dash.begin(80);
    
    Serial.println("═══════════════════════════════════════════════════");
    Serial.printf("  Dashboard ready: http://%s\n", WiFi.localIP().toString().c_str());
    Serial.println("  Open in browser and tune your parameters!");
    Serial.println("═══════════════════════════════════════════════════\n");
}


/* ═══════════════════════════════════════════════════════════════════════════
 * LOOP
 * ═══════════════════════════════════════════════════════════════════════════ */

void loop() {
    // REQUIRED: Handle dashboard events
    DebugDashboard::instance().loop();
    
    // Apply LED settings in real-time
    if (ledEnabled) {
        analogWrite(LED_PIN, ledBrightness);
    } else {
        analogWrite(LED_PIN, 0);
    }
    
    // Your other code here...
    
    delay(10);
}


/* ═══════════════════════════════════════════════════════════════════════════
 * PLATFORMIO.INI EXAMPLE
 * ═══════════════════════════════════════════════════════════════════════════
 * 
 * [env:esp32]
 * platform = espressif32
 * board = esp32dev
 * framework = arduino
 * monitor_speed = 115200
 * lib_deps = 
 *     links2004/WebSockets@^2.4.0
 *     bblanchon/ArduinoJson@^6.21.0
 * 
 * ═══════════════════════════════════════════════════════════════════════════ */
