/*
 * =============================================================================
 * FILE:        setup_wizard.cpp
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * =============================================================================
 */

#include "setup_wizard.h"
#include "esp_log.h"

static const char* TAG = "Wizard";

/* Colors */
#define COLOR_BG      lv_color_hex(0x0f0f1a)
#define COLOR_CARD    lv_color_hex(0x1a1a2e)
#define COLOR_PRIMARY lv_color_hex(0x7c5cff)
#define COLOR_TEXT    lv_color_hex(0xe0e0e0)
#define COLOR_DIM     lv_color_hex(0x888888)
#define COLOR_GREEN   lv_color_hex(0x00ff88)

/* =============================================================================
 * SINGLETON
 * ========================================================================== */

SetupWizard& SetupWizard::instance() {
    static SetupWizard inst;
    return inst;
}

SetupWizard::SetupWizard()
    : _step(WizardStep::WELCOME),
      _done_cb(nullptr),
      _screen(nullptr),
      _device_count(0),
      _room_count(0),
      _ta_ssid(nullptr),
      _ta_pass(nullptr),
      _ta_room_name(nullptr),
      _device_list_obj(nullptr),
      _keyboard(nullptr) {
    memset(_ssid, 0, sizeof(_ssid));
    memset(_password, 0, sizeof(_password));
    memset(_devices, 0, sizeof(_devices));
    memset(_wizard_rooms, 0, sizeof(_wizard_rooms));
    memset(_ta_device_names, 0, sizeof(_ta_device_names));
    strcpy(_ssid, "SmartHome");
    strcpy(_password, "smarthome123");
}

bool SetupWizard::needsSetup() {
    return !ConfigStore::instance().getBool("wizard_done", false);
}

WizardStep SetupWizard::getStep() const {
    return _step;
}

/* =============================================================================
 * LAUNCH
 * ========================================================================== */

void SetupWizard::launch(WizardDoneCb on_done) {
    _done_cb = on_done;
    _step    = WizardStep::WELCOME;
    ESP_LOGI(TAG, "Setup wizard launched");
    buildWelcome();
}

/* =============================================================================
 * NAVIGATION
 * ========================================================================== */

void SetupWizard::clearScreen() {
    if (_keyboard) {
        lv_obj_delete(_keyboard);
        _keyboard = nullptr;
    }
    lv_obj_t* scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, COLOR_BG, 0);
}

void SetupWizard::goNext() {
    switch (_step) {
        case WizardStep::WELCOME:
            _step = WizardStep::NETWORK;
            buildNetwork();
            break;
        case WizardStep::NETWORK:
            /* Capture text fields */
            if (_ta_ssid)
                strncpy(_ssid, lv_textarea_get_text(_ta_ssid), 31);
            if (_ta_pass)
                strncpy(_password, lv_textarea_get_text(_ta_pass), 31);
            ESP_LOGI(TAG, "Network: SSID=\"%s\"", _ssid);
            _step = WizardStep::SCANNING;
            buildScanning();
            break;
        case WizardStep::SCANNING:
            _step = WizardStep::NAME_DEVICES;
            buildNameDevices();
            break;
        case WizardStep::NAME_DEVICES:
            /* Capture device names */
            for (uint8_t i = 0; i < _device_count; i++) {
                if (_ta_device_names[i]) {
                    strncpy(_devices[i].name, lv_textarea_get_text(_ta_device_names[i]),
                            REGISTRY_NAME_LEN - 1);
                }
            }
            _step = WizardStep::ROOMS;
            buildRooms();
            break;
        case WizardStep::ROOMS:
            _step = WizardStep::COMPLETE;
            buildComplete();
            break;
        default:
            break;
    }
}

void SetupWizard::goBack() {
    switch (_step) {
        case WizardStep::NETWORK:
            _step = WizardStep::WELCOME;
            buildWelcome();
            break;
        case WizardStep::SCANNING:
            _step = WizardStep::NETWORK;
            buildNetwork();
            break;
        case WizardStep::NAME_DEVICES:
            _step = WizardStep::SCANNING;
            buildScanning();
            break;
        case WizardStep::ROOMS:
            _step = WizardStep::NAME_DEVICES;
            buildNameDevices();
            break;
        default:
            break;
    }
}

/* =============================================================================
 * STATIC EVENT HANDLERS
 * ========================================================================== */

void SetupWizard::onStartBtn(lv_event_t* e) {
    SetupWizard::instance().goNext();
}
void SetupWizard::onNextBtn(lv_event_t* e) {
    SetupWizard::instance().goNext();
}
void SetupWizard::onBackBtn(lv_event_t* e) {
    SetupWizard::instance().goBack();
}
void SetupWizard::onFinishBtn(lv_event_t* e) {
    SetupWizard::instance().finishSetup();
}
void SetupWizard::onAddRoomBtn(lv_event_t* e) {
    SetupWizard& w = SetupWizard::instance();
    if (w._room_count < MAX_WIZARD_ROOMS && w._ta_room_name) {
        const char* name = lv_textarea_get_text(w._ta_room_name);
        if (strlen(name) > 0) {
            strncpy(w._wizard_rooms[w._room_count].name, name, ROOM_NAME_LEN - 1);
            w._wizard_rooms[w._room_count].active = true;
            w._room_count++;
            lv_textarea_set_text(w._ta_room_name, "");
            ESP_LOGI(TAG, "Room added: \"%s\"", name);
            /* Rebuild to show updated room list */
            w.buildRooms();
        }
    }
}

/* =============================================================================
 * HELPER: Navigation bar (Back + step indicator + Next)
 * ========================================================================== */

static void addNavBar(lv_obj_t* parent, int step, int total, lv_event_cb_t back_cb,
                      lv_event_cb_t next_cb, const char* next_text = "Next " LV_SYMBOL_RIGHT) {
    lv_obj_t* bar = lv_obj_create(parent);
    lv_obj_set_size(bar, 300, 40);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -5);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_opa(bar, 0, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);

    if (back_cb) {
        lv_obj_t* btn_back = lv_btn_create(bar);
        lv_obj_set_size(btn_back, 80, 32);
        lv_obj_set_style_bg_color(btn_back, lv_color_hex(0x333333), 0);
        lv_obj_add_event_cb(btn_back, back_cb, LV_EVENT_CLICKED, nullptr);
        lv_obj_t* lb = lv_label_create(btn_back);
        lv_label_set_text(lb, LV_SYMBOL_LEFT " Back");
        lv_obj_center(lb);
    } else {
        lv_obj_t* spacer = lv_obj_create(bar);
        lv_obj_set_size(spacer, 80, 1);
        lv_obj_set_style_bg_opa(spacer, 0, 0);
        lv_obj_set_style_border_width(spacer, 0, 0);
    }

    /* Step indicator */
    char step_str[16];
    snprintf(step_str, sizeof(step_str), "%d / %d", step, total);
    lv_obj_t* lbl_step = lv_label_create(bar);
    lv_label_set_text(lbl_step, step_str);
    lv_obj_set_style_text_color(lbl_step, COLOR_DIM, 0);

    if (next_cb) {
        lv_obj_t* btn_next = lv_btn_create(bar);
        lv_obj_set_size(btn_next, 80, 32);
        lv_obj_set_style_bg_color(btn_next, COLOR_PRIMARY, 0);
        lv_obj_add_event_cb(btn_next, next_cb, LV_EVENT_CLICKED, nullptr);
        lv_obj_t* ln = lv_label_create(btn_next);
        lv_label_set_text(ln, next_text);
        lv_obj_center(ln);
    }
}

/* =============================================================================
 * STEP 1: WELCOME
 * ========================================================================== */

void SetupWizard::buildWelcome() {
    clearScreen();
    lv_obj_t* scr = lv_screen_active();

    lv_obj_t* title = lv_label_create(scr);
    lv_label_set_text(title, "Welcome to");
    lv_obj_set_style_text_color(title, COLOR_DIM, 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -50);

    lv_obj_t* brand = lv_label_create(scr);
    lv_label_set_text(brand, "Smart Home");
    lv_obj_set_style_text_font(brand, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(brand, lv_color_hex(0xffffff), 0);
    lv_obj_align(brand, LV_ALIGN_CENTER, 0, -15);

    lv_obj_t* sub = lv_label_create(scr);
    lv_label_set_text(sub, "Let's set up your system");
    lv_obj_set_style_text_color(sub, COLOR_DIM, 0);
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, 20);

    lv_obj_t* btn = lv_btn_create(scr);
    lv_obj_set_size(btn, 160, 44);
    lv_obj_align(btn, LV_ALIGN_CENTER, 0, 70);
    lv_obj_set_style_bg_color(btn, COLOR_PRIMARY, 0);
    lv_obj_add_event_cb(btn, onStartBtn, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* lbl = lv_label_create(btn);
    lv_label_set_text(lbl, "Start " LV_SYMBOL_RIGHT);
    lv_obj_center(lbl);
}

/* =============================================================================
 * STEP 2: NETWORK
 * ========================================================================== */

void SetupWizard::buildNetwork() {
    clearScreen();
    lv_obj_t* scr = lv_screen_active();

    lv_obj_t* title = lv_label_create(scr);
    lv_label_set_text(title, "Network Setup");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 10, 8);

    /* SSID */
    lv_obj_t* lbl_ssid = lv_label_create(scr);
    lv_label_set_text(lbl_ssid, "WiFi Name:");
    lv_obj_set_style_text_color(lbl_ssid, COLOR_DIM, 0);
    lv_obj_align(lbl_ssid, LV_ALIGN_TOP_LEFT, 10, 38);

    _ta_ssid = lv_textarea_create(scr);
    lv_textarea_set_text(_ta_ssid, _ssid);
    lv_textarea_set_one_line(_ta_ssid, true);
    lv_obj_set_size(_ta_ssid, 200, 36);
    lv_obj_align(_ta_ssid, LV_ALIGN_TOP_LEFT, 110, 32);

    /* Password */
    lv_obj_t* lbl_pass = lv_label_create(scr);
    lv_label_set_text(lbl_pass, "Password:");
    lv_obj_set_style_text_color(lbl_pass, COLOR_DIM, 0);
    lv_obj_align(lbl_pass, LV_ALIGN_TOP_LEFT, 10, 78);

    _ta_pass = lv_textarea_create(scr);
    lv_textarea_set_text(_ta_pass, _password);
    lv_textarea_set_one_line(_ta_pass, true);
    lv_textarea_set_password_mode(_ta_pass, true);
    lv_obj_set_size(_ta_pass, 200, 36);
    lv_obj_align(_ta_pass, LV_ALIGN_TOP_LEFT, 110, 72);

    /* On-screen keyboard */
    _keyboard = lv_keyboard_create(scr);
    lv_obj_set_size(_keyboard, 320, 110);
    lv_obj_align(_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(_keyboard, _ta_ssid);

    /* Focus switches keyboard target */
    lv_obj_add_event_cb(
            _ta_ssid,
            [](lv_event_t* e) {
                SetupWizard& w = SetupWizard::instance();
                if (w._keyboard)
                    lv_keyboard_set_textarea(w._keyboard, w._ta_ssid);
            },
            LV_EVENT_FOCUSED, nullptr);

    lv_obj_add_event_cb(
            _ta_pass,
            [](lv_event_t* e) {
                SetupWizard& w = SetupWizard::instance();
                if (w._keyboard)
                    lv_keyboard_set_textarea(w._keyboard, w._ta_pass);
            },
            LV_EVENT_FOCUSED, nullptr);

    addNavBar(scr, 1, 5, onBackBtn, onNextBtn);
}

/* =============================================================================
 * STEP 3: SCANNING
 * ========================================================================== */

void SetupWizard::buildScanning() {
    clearScreen();
    lv_obj_t* scr = lv_screen_active();

    lv_obj_t* title = lv_label_create(scr);
    lv_label_set_text(title, "Scanning for Devices...");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 10, 8);

    /* Spinner */
    lv_obj_t* spinner = lv_spinner_create(scr);
    lv_obj_set_size(spinner, 30, 30);
    lv_obj_align(spinner, LV_ALIGN_TOP_RIGHT, -10, 5);

    /* Device list from registry */
    _device_list_obj = lv_list_create(scr);
    lv_obj_set_size(_device_list_obj, 300, 140);
    lv_obj_align(_device_list_obj, LV_ALIGN_TOP_MID, 0, 38);

    /* Pull paired devices from the directory. */
    _device_count = 0;
    DeviceDirectory::instance().forEach([&](const DeviceEntry& dev) {
        if (_device_count >= MAX_WIZARD_DEVICES) {
            return false;
        }
        _devices[_device_count].uid  = dev.uid;
        _devices[_device_count].type = dev.type;
        strncpy(_devices[_device_count].name, dev.name, REGISTRY_NAME_LEN - 1);
        _devices[_device_count].name[REGISTRY_NAME_LEN - 1] = '\0';
        _devices[_device_count].active                      = true;
        _device_count++;

        char item[64];
        snprintf(item, sizeof(item), "%s  %s  0x%04X",
                 dev.isOnline() ? LV_SYMBOL_OK : LV_SYMBOL_CLOSE, deviceTypeName(dev.type),
                 dev.uid);
        lv_list_add_text(_device_list_obj, item);
        return true;
    });

    if (_device_count == 0) {
        lv_list_add_text(_device_list_obj, "No devices found yet...");
        lv_list_add_text(_device_list_obj, "Make sure devices are powered on");
    }

    char found[32];
    snprintf(found, sizeof(found), "%d device(s) found", _device_count);
    lv_obj_t* lbl_count = lv_label_create(scr);
    lv_label_set_text(lbl_count, found);
    lv_obj_set_style_text_color(lbl_count, COLOR_GREEN, 0);
    lv_obj_align(lbl_count, LV_ALIGN_BOTTOM_MID, 0, -50);

    addNavBar(scr, 2, 5, onBackBtn, onNextBtn);
}

/* =============================================================================
 * STEP 4: NAME DEVICES
 * ========================================================================== */

void SetupWizard::buildNameDevices() {
    clearScreen();
    lv_obj_t* scr = lv_screen_active();

    lv_obj_t* title = lv_label_create(scr);
    lv_label_set_text(title, "Name Your Devices");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 10, 5);

    /* Scrollable container for device list */
    lv_obj_t* cont = lv_obj_create(scr);
    lv_obj_set_size(cont, 310, 100);
    lv_obj_align(cont, LV_ALIGN_TOP_MID, 0, 28);
    lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_color(cont, COLOR_CARD, 0);
    lv_obj_set_style_pad_gap(cont, 6, 0);

    for (uint8_t i = 0; i < _device_count; i++) {
        lv_obj_t* row = lv_obj_create(cont);
        lv_obj_set_size(row, 280, 38);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_bg_opa(row, 0, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 2, 0);

        char uid_str[16];
        snprintf(uid_str, sizeof(uid_str), "%04X", _devices[i].uid);
        lv_obj_t* lbl = lv_label_create(row);
        lv_label_set_text(lbl, uid_str);
        lv_obj_set_style_text_color(lbl, COLOR_DIM, 0);
        lv_obj_set_width(lbl, 50);

        _ta_device_names[i] = lv_textarea_create(row);
        lv_textarea_set_text(_ta_device_names[i], _devices[i].name);
        lv_textarea_set_one_line(_ta_device_names[i], true);
        lv_obj_set_flex_grow(_ta_device_names[i], 1);
        lv_obj_set_height(_ta_device_names[i], 32);
    }

    /* Keyboard */
    _keyboard = lv_keyboard_create(scr);
    lv_obj_set_size(_keyboard, 320, 100);
    lv_obj_align(_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    if (_device_count > 0 && _ta_device_names[0]) {
        lv_keyboard_set_textarea(_keyboard, _ta_device_names[0]);
    }

    /* Wire focus to keyboard */
    for (uint8_t i = 0; i < _device_count; i++) {
        lv_obj_add_event_cb(
                _ta_device_names[i],
                [](lv_event_t* e) {
                    SetupWizard& w = SetupWizard::instance();
                    if (w._keyboard) {
                        lv_keyboard_set_textarea(w._keyboard, (lv_obj_t*)lv_event_get_target(e));
                    }
                },
                LV_EVENT_FOCUSED, nullptr);
    }

    addNavBar(scr, 3, 5, onBackBtn, onNextBtn);
}

/* =============================================================================
 * STEP 5: ROOMS
 * ========================================================================== */

void SetupWizard::buildRooms() {
    clearScreen();
    lv_obj_t* scr = lv_screen_active();

    lv_obj_t* title = lv_label_create(scr);
    lv_label_set_text(title, "Create Rooms");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 10, 5);

    /* Add room input */
    _ta_room_name = lv_textarea_create(scr);
    lv_textarea_set_placeholder_text(_ta_room_name, "Room name...");
    lv_textarea_set_one_line(_ta_room_name, true);
    lv_obj_set_size(_ta_room_name, 200, 34);
    lv_obj_align(_ta_room_name, LV_ALIGN_TOP_LEFT, 10, 30);

    lv_obj_t* btn_add = lv_btn_create(scr);
    lv_obj_set_size(btn_add, 80, 34);
    lv_obj_align_to(btn_add, _ta_room_name, LV_ALIGN_OUT_RIGHT_MID, 10, 0);
    lv_obj_set_style_bg_color(btn_add, COLOR_PRIMARY, 0);
    lv_obj_add_event_cb(btn_add, onAddRoomBtn, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* la = lv_label_create(btn_add);
    lv_label_set_text(la, LV_SYMBOL_PLUS " Add");
    lv_obj_center(la);

    /* Existing rooms list */
    lv_obj_t* room_cont = lv_obj_create(scr);
    lv_obj_set_size(room_cont, 300, 115);
    lv_obj_align(room_cont, LV_ALIGN_TOP_MID, 0, 70);
    lv_obj_set_flex_flow(room_cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_color(room_cont, COLOR_CARD, 0);
    lv_obj_set_style_pad_gap(room_cont, 4, 0);

    for (uint8_t r = 0; r < _room_count; r++) {
        if (!_wizard_rooms[r].active)
            continue;

        lv_obj_t* room_lbl = lv_label_create(room_cont);
        lv_label_set_text_fmt(room_lbl, LV_SYMBOL_HOME " %s", _wizard_rooms[r].name);
        lv_obj_set_style_text_color(room_lbl, COLOR_GREEN, 0);

        /* Checkboxes for each device */
        for (uint8_t d = 0; d < _device_count; d++) {
            lv_obj_t* cb = lv_checkbox_create(room_cont);
            lv_checkbox_set_text(cb, _devices[d].name);
            if (_wizard_rooms[r].device_assigned[d]) {
                lv_obj_add_state(cb, LV_STATE_CHECKED);
            }

            /* Store room+device index in user data for the callback */
            uint16_t key = (r << 8) | d;
            lv_obj_add_event_cb(
                    cb,
                    [](lv_event_t* e) {
                        uint16_t k     = (uint16_t)(uintptr_t)lv_event_get_user_data(e);
                        uint8_t ri     = k >> 8;
                        uint8_t di     = k & 0xFF;
                        SetupWizard& w = SetupWizard::instance();
                        bool checked   = lv_obj_has_state((lv_obj_t*)lv_event_get_target(e),
                                                          LV_STATE_CHECKED);
                        w._wizard_rooms[ri].device_assigned[di] = checked;
                    },
                    LV_EVENT_VALUE_CHANGED, (void*)(uintptr_t)key);
        }
    }

    if (_room_count == 0) {
        lv_obj_t* hint = lv_label_create(room_cont);
        lv_label_set_text(hint, "No rooms yet. Add one above.");
        lv_obj_set_style_text_color(hint, COLOR_DIM, 0);
    }

    /* Keyboard for room name input */
    _keyboard = lv_keyboard_create(scr);
    lv_obj_set_size(_keyboard, 320, 45);
    lv_obj_align(_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(_keyboard, _ta_room_name);

    addNavBar(scr, 4, 5, onBackBtn, onNextBtn);
}

/* =============================================================================
 * STEP 6: COMPLETE
 * ========================================================================== */

void SetupWizard::buildComplete() {
    clearScreen();
    lv_obj_t* scr = lv_screen_active();

    lv_obj_t* check = lv_label_create(scr);
    lv_label_set_text(check, LV_SYMBOL_OK);
    lv_obj_set_style_text_font(check, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(check, COLOR_GREEN, 0);
    lv_obj_align(check, LV_ALIGN_CENTER, 0, -60);

    lv_obj_t* title = lv_label_create(scr);
    lv_label_set_text(title, "Setup Complete!");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xffffff), 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -30);

    char summary[64];
    snprintf(summary, sizeof(summary), "%d devices  •  %d rooms", _device_count, _room_count);
    lv_obj_t* lbl_sum = lv_label_create(scr);
    lv_label_set_text(lbl_sum, summary);
    lv_obj_set_style_text_color(lbl_sum, COLOR_DIM, 0);
    lv_obj_align(lbl_sum, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t* lbl_net = lv_label_create(scr);
    lv_label_set_text_fmt(lbl_net, "Network: %s", _ssid);
    lv_obj_set_style_text_color(lbl_net, COLOR_DIM, 0);
    lv_obj_align(lbl_net, LV_ALIGN_CENTER, 0, 20);

    lv_obj_t* btn = lv_btn_create(scr);
    lv_obj_set_size(btn, 160, 44);
    lv_obj_align(btn, LV_ALIGN_CENTER, 0, 65);
    lv_obj_set_style_bg_color(btn, COLOR_GREEN, 0);
    lv_obj_add_event_cb(btn, onFinishBtn, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* lf = lv_label_create(btn);
    lv_label_set_text(lf, LV_SYMBOL_OK " Finish");
    lv_obj_set_style_text_color(lf, lv_color_hex(0x000000), 0);
    lv_obj_center(lf);
}

/* =============================================================================
 * FINISH: SAVE EVERYTHING TO NVS
 * ========================================================================== */

void SetupWizard::finishSetup() {
    ESP_LOGI(TAG, "Saving setup...");

    ConfigStore& cfg = ConfigStore::instance();

    /* Save network config */
    cfg.setString("ap_ssid", _ssid);
    cfg.setString("ap_pass", _password);

    /*
     * Create rooms and assign devices. Membership is one-sided in v2: the
     * device records its room, the room holds no list. So assignment is a
     * write to the device entry, and the name the user typed is applied here
     * too - the wizard is the only place they get to set it.
     */
    RoomDirectory& rooms     = RoomDirectory::instance();
    DeviceDirectory& devices = DeviceDirectory::instance();
    rooms.begin();

    for (uint8_t r = 0; r < _room_count; r++) {
        if (!_wizard_rooms[r].active) {
            continue;
        }
        const uint16_t room_uid = rooms.create(_wizard_rooms[r].name);
        if (!uidIsAssignable(room_uid)) {
            ESP_LOGW(TAG, "could not create room \"%s\"", _wizard_rooms[r].name);
            continue;
        }
        for (uint8_t d = 0; d < _device_count; d++) {
            if (_wizard_rooms[r].device_assigned[d]) {
                devices.setRoom(_devices[d].uid, room_uid);
            }
        }
    }

    for (uint8_t d = 0; d < _device_count; d++) {
        if (_devices[d].name[0] != '\0') {
            devices.rename(_devices[d].uid, _devices[d].name);
        }
    }

    rooms.save();
    devices.save();

    /* Mark wizard as complete */
    cfg.setBool("wizard_done", true);

    ESP_LOGI(TAG, "Setup complete! Saved %d devices, %d rooms", _device_count, _room_count);

    /* Clear screen and call completion callback */
    clearScreen();
    if (_done_cb) {
        _done_cb();
    }
}
