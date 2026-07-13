/**
 * @file main.cpp
 * @brief Doorbell Inside Unit - ESP-NOW Receiver Test.
 * @author AbedX69
 * @date 2026-02-23
 * 
 * Simple test for the inside unit that receives doorbell alerts.
 * Run this on a separate ESP32-S3 to test the ESP-NOW communication.
 * 
 * Hardware:
 *   - Any ESP32-S3 board (DevKitC, XIAO, etc.)
 *   - Optional: speaker for chime, display for notifications
 */

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "doorbell.h"

static const char* TAG = "DoorbellInside";

/* Must match outdoor unit! */
#define ESPNOW_CHANNEL  1

/* Global doorbell instance */
static Doorbell doorbell;

/* Outdoor unit MAC (fill in after you get it from outdoor unit logs) */
static uint8_t outdoor_unit_mac[6] = {0};  // Will be filled on first receive

/**
 * @brief Called when doorbell message is received.
 */
static void onDoorbellMessage(const DoorbellMessage* msg, 
                               const uint8_t* sender_mac,
                               void* ctx) {
    
    /* Store sender MAC for later use (door unlock, etc.) */
    memcpy(outdoor_unit_mac, sender_mac, 6);
    
    switch (msg->type) {
        case DOORBELL_MSG_RING:
            ESP_LOGI(TAG, "");
            ESP_LOGI(TAG, "╔═══════════════════════════════════════════════════════╗");
            ESP_LOGI(TAG, "║                                                       ║");
            ESP_LOGI(TAG, "║   🔔  SOMEONE IS AT THE DOOR!  🔔                     ║");
            ESP_LOGI(TAG, "║                                                       ║");
            ESP_LOGI(TAG, "║   Ring count: %-5d                                   ║", msg->ring_count);
            ESP_LOGI(TAG, "║   Device ID:  %-5d                                   ║", msg->device_id);
            ESP_LOGI(TAG, "║   From: %02X:%02X:%02X:%02X:%02X:%02X                         ║",
                     sender_mac[0], sender_mac[1], sender_mac[2],
                     sender_mac[3], sender_mac[4], sender_mac[5]);
            ESP_LOGI(TAG, "║                                                       ║");
            ESP_LOGI(TAG, "╚═══════════════════════════════════════════════════════╝");
            ESP_LOGI(TAG, "");
            
            /* TODO: Here you would:
             * - Play chime sound via MAX98357
             * - Show notification on ILI9341 display
             * - Start showing video stream from outdoor unit
             * - Send push notification to phone app
             */
            break;
            
        case DOORBELL_MSG_DOOR_OPEN:
            ESP_LOGI(TAG, "🚪 Door open command received (but we're the inside unit!)");
            break;
            
        default:
            ESP_LOGD(TAG, "Unknown message type: 0x%02X", msg->type);
    }
}

/**
 * @brief Test sending door unlock command.
 * 
 * In a real application, this would be triggered by a button press
 * on the inside unit or from the phone app.
 */
static void testDoorUnlock() {
    if (outdoor_unit_mac[0] == 0 && outdoor_unit_mac[1] == 0) {
        ESP_LOGW(TAG, "No outdoor unit MAC yet - wait for first ring");
        return;
    }
    
    ESP_LOGI(TAG, "Sending door unlock command...");
    doorbell.sendDoorOpen(outdoor_unit_mac);
}

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "═══════════════════════════════════════════");
    ESP_LOGI(TAG, "  INTERCOM INSIDE UNIT (Receiver Test)");
    ESP_LOGI(TAG, "═══════════════════════════════════════════");
    
    /* ─────────────────────────────────────────────────────────────────────
     * Initialize Doorbell as Receiver
     * ───────────────────────────────────────────────────────────────────── */
    
    if (!doorbell.initReceiver(ESPNOW_CHANNEL)) {
        ESP_LOGE(TAG, "Failed to initialize doorbell receiver!");
        return;
    }
    
    doorbell.setRecvCallback(onDoorbellMessage, nullptr);
    
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "Waiting for doorbell alerts on channel %d...", ESPNOW_CHANNEL);
    ESP_LOGI(TAG, "Press the button on the outdoor unit to test.");
    ESP_LOGI(TAG, "");
    
    /* ─────────────────────────────────────────────────────────────────────
     * Main Loop
     * ───────────────────────────────────────────────────────────────────── */
    
    uint32_t counter = 0;
    
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        counter++;
        
        /* Print heartbeat */
        ESP_LOGI(TAG, "Listening... (%lu)", (unsigned long)counter);
        
        /* Every 30 seconds, test door unlock if we have the outdoor unit MAC */
        // if (counter % 6 == 0) {
        //     testDoorUnlock();
        // }
    }
}
