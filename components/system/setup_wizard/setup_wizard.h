/*
 * =============================================================================
 * FILE:        setup_wizard.h
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * LICENSE:     MIT
 * =============================================================================
 * 
 * Setup Wizard — First-boot LVGL touchscreen setup flow.
 * 
 * Runs once on the controller's first power-on. Walks the user
 * through everything needed to get the system running:
 * 
 *   Step 1: Welcome screen
 *   Step 2: Name your network (AP SSID + password)
 *   Step 3: Scan for devices (shows discovered devices live)
 *   Step 4: Name each device
 *   Step 5: Create rooms + assign devices
 *   Step 6: Done — save and reboot into normal mode
 * 
 * After completion, sets CONFIGURED=true in NVS so the wizard
 * never runs again (unless factory reset).
 * 
 * =============================================================================
 * 
 *     ┌────────────────────────────────────┐
 *     │         Welcome to                 │
 *     │        Smart Home!                 │
 *     │                                    │
 *     │    Tap to begin setup              │
 *     │                                    │
 *     │           [Start →]               │
 *     └────────────────────────────────────┘
 *                    ↓
 *     ┌────────────────────────────────────┐
 *     │    Network Setup (1/5)             │
 *     │                                    │
 *     │    WiFi Name: [SmartHome     ]     │
 *     │    Password:  [••••••••••    ]     │
 *     │                                    │
 *     │         [← Back]  [Next →]         │
 *     └────────────────────────────────────┘
 *                    ↓
 *     ┌────────────────────────────────────┐
 *     │    Scanning... (2/5)               │
 *     │                                    │
 *     │    ● Kitchen Light    LIGHT        │
 *     │    ● Temp Sensor      SENSOR       │
 *     │    ○ (scanning...)                 │
 *     │                                    │
 *     │         [← Back]  [Next →]         │
 *     └────────────────────────────────────┘
 *                    ↓
 *     ┌────────────────────────────────────┐
 *     │    Name Devices (3/5)              │
 *     │                                    │
 *     │    LIGHT ...A2:F3                  │
 *     │    Name: [Kitchen Light     ]      │
 *     │                                    │
 *     │    SENSOR ...B1:04                 │
 *     │    Name: [Living Room Sensor]      │
 *     │                                    │
 *     │         [← Back]  [Next →]         │
 *     └────────────────────────────────────┘
 *                    ↓
 *     ┌────────────────────────────────────┐
 *     │    Rooms (4/5)                     │
 *     │                                    │
 *     │    [+ Add Room]                    │
 *     │                                    │
 *     │    Kitchen                         │
 *     │      ☑ Kitchen Light               │
 *     │      ☑ Living Room Sensor          │
 *     │                                    │
 *     │         [← Back]  [Next →]         │
 *     └────────────────────────────────────┘
 *                    ↓
 *     ┌────────────────────────────────────┐
 *     │         Setup Complete!            │
 *     │                                    │
 *     │    2 devices configured            │
 *     │    1 room created                  │
 *     │                                    │
 *     │           [Finish ✓]              │
 *     └────────────────────────────────────┘
 * 
 * =============================================================================
 */

#ifndef SETUP_WIZARD_H
#define SETUP_WIZARD_H

#include <cstdint>
#include "esp_err.h"
#include "lvgl.h"
#include "config_store.h"
#include "device_directory.h"
#include "room_directory.h"

/* ─── Wizard State ───────────────────────────────────────────────────────── */

enum class WizardStep : uint8_t {
    WELCOME,
    NETWORK,
    SCANNING,
    NAME_DEVICES,
    ROOMS,
    COMPLETE,
};

/* ─── Completion callback ────────────────────────────────────────────────── */

using WizardDoneCb = void (*)(void);

/* ─── Main Class ─────────────────────────────────────────────────────────── */

class SetupWizard {
public:
    static SetupWizard& instance();
    SetupWizard(const SetupWizard&)            = delete;
    SetupWizard& operator=(const SetupWizard&) = delete;

    /**
     * @brief Check if wizard needs to run (first boot).
     * @return true if setup hasn't been completed yet
     */
    bool needsSetup();

    /**
     * @brief Launch the wizard UI on the current LVGL display.
     * Takes over the screen. Call from app_main before building
     * the normal UI.
     * 
     * @param on_done  Called when wizard completes (build normal UI here)
     */
    void launch(WizardDoneCb on_done);

    /** @brief Get current step */
    WizardStep getStep() const;

private:
    SetupWizard();
    ~SetupWizard() = default;

    void buildWelcome();
    void buildNetwork();
    void buildScanning();
    void buildNameDevices();
    void buildRooms();
    void buildComplete();

    void goNext();
    void goBack();
    void finishSetup();
    void clearScreen();

    /* LVGL event callbacks (static, forward to instance) */
    static void onStartBtn(lv_event_t* e);
    static void onNextBtn(lv_event_t* e);
    static void onBackBtn(lv_event_t* e);
    static void onFinishBtn(lv_event_t* e);
    static void onAddRoomBtn(lv_event_t* e);

    WizardStep _step;
    WizardDoneCb _done_cb;
    lv_obj_t* _screen;

    /* Network config (captured in step 2) */
    char _ssid[32];
    char _password[32];

    /* Device naming (captured in step 4) */
    struct DeviceNameEntry {
        uint16_t uid;
        char name[REGISTRY_NAME_LEN];
        DeviceType type;
        bool active;
    };
    static const uint8_t MAX_WIZARD_DEVICES = 8;
    DeviceNameEntry _devices[MAX_WIZARD_DEVICES];
    uint8_t _device_count;

    /* Room creation (captured in step 5) */
    struct WizardRoom {
        char name[ROOM_NAME_LEN];
        bool device_assigned[MAX_WIZARD_DEVICES];
        bool active;
    };
    static const uint8_t MAX_WIZARD_ROOMS = 4;
    WizardRoom _wizard_rooms[MAX_WIZARD_ROOMS];
    uint8_t _room_count;

    /* LVGL refs for text input */
    lv_obj_t* _ta_ssid;
    lv_obj_t* _ta_pass;
    lv_obj_t* _ta_device_names[MAX_WIZARD_DEVICES];
    lv_obj_t* _ta_room_name;
    lv_obj_t* _device_list_obj;
    lv_obj_t* _keyboard;
};

#endif  // SETUP_WIZARD_H
