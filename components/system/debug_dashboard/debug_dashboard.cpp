/**
 * @file debug_dashboard.cpp
 * @brief Real-time debug dashboard implementation.
 */

#include "debug_dashboard.h"
#include <ArduinoJson.h>

static const char* TAG = "Dashboard";

/* ═══════════════════════════════════════════════════════════════════════════
 * EMBEDDED HTML/CSS/JS
 * ═══════════════════════════════════════════════════════════════════════════ */

static const char DASHBOARD_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>Debug Dashboard</title>
    <style>
        * { box-sizing: border-box; margin: 0; padding: 0; }
        body {
            font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, sans-serif;
            background: #1a1a2e;
            color: #eee;
            padding: 20px;
            min-height: 100vh;
        }
        h1 {
            color: #00d9ff;
            margin-bottom: 20px;
            font-size: 24px;
        }
        .status {
            position: fixed;
            top: 10px;
            right: 10px;
            padding: 8px 16px;
            border-radius: 20px;
            font-size: 12px;
            font-weight: bold;
        }
        .connected { background: #00c853; color: #000; }
        .disconnected { background: #ff1744; color: #fff; }
        
        .section {
            background: #16213e;
            border-radius: 12px;
            padding: 20px;
            margin-bottom: 20px;
        }
        .section h2 {
            color: #00d9ff;
            font-size: 14px;
            text-transform: uppercase;
            letter-spacing: 1px;
            margin-bottom: 15px;
            opacity: 0.8;
        }
        
        .control {
            display: flex;
            align-items: center;
            padding: 12px 0;
            border-bottom: 1px solid #0f3460;
        }
        .control:last-child { border-bottom: none; }
        
        .control-name {
            flex: 0 0 140px;
            font-weight: 500;
            color: #ccc;
        }
        .control-input {
            flex: 1;
            display: flex;
            align-items: center;
            gap: 10px;
        }
        .control-value {
            flex: 0 0 80px;
            text-align: right;
            font-family: 'Monaco', 'Consolas', monospace;
            color: #00d9ff;
            font-size: 14px;
        }
        
        /* Sliders */
        input[type="range"] {
            flex: 1;
            height: 6px;
            border-radius: 3px;
            background: #0f3460;
            outline: none;
            -webkit-appearance: none;
        }
        input[type="range"]::-webkit-slider-thumb {
            -webkit-appearance: none;
            width: 20px;
            height: 20px;
            border-radius: 50%;
            background: #00d9ff;
            cursor: pointer;
            box-shadow: 0 2px 6px rgba(0,217,255,0.3);
        }
        input[type="range"]::-webkit-slider-thumb:hover {
            background: #00f7ff;
            transform: scale(1.1);
        }
        
        /* Toggle */
        .toggle {
            position: relative;
            width: 50px;
            height: 26px;
        }
        .toggle input {
            opacity: 0;
            width: 0;
            height: 0;
        }
        .toggle-slider {
            position: absolute;
            cursor: pointer;
            top: 0; left: 0; right: 0; bottom: 0;
            background: #0f3460;
            border-radius: 26px;
            transition: 0.3s;
        }
        .toggle-slider:before {
            position: absolute;
            content: "";
            height: 20px;
            width: 20px;
            left: 3px;
            bottom: 3px;
            background: #ccc;
            border-radius: 50%;
            transition: 0.3s;
        }
        .toggle input:checked + .toggle-slider {
            background: #00d9ff;
        }
        .toggle input:checked + .toggle-slider:before {
            transform: translateX(24px);
            background: #fff;
        }
        
        /* Text input */
        input[type="text"] {
            flex: 1;
            background: #0f3460;
            border: 1px solid #1a3a6e;
            border-radius: 6px;
            padding: 8px 12px;
            color: #fff;
            font-size: 14px;
            outline: none;
        }
        input[type="text"]:focus {
            border-color: #00d9ff;
        }
        
        /* Buttons */
        .actions {
            display: flex;
            flex-wrap: wrap;
            gap: 10px;
        }
        .action-btn {
            background: linear-gradient(135deg, #667eea 0%, #764ba2 100%);
            border: none;
            border-radius: 8px;
            padding: 12px 24px;
            color: #fff;
            font-size: 14px;
            font-weight: 600;
            cursor: pointer;
            transition: all 0.2s;
        }
        .action-btn:hover {
            transform: translateY(-2px);
            box-shadow: 0 4px 12px rgba(102,126,234,0.4);
        }
        .action-btn:active {
            transform: translateY(0);
        }
        
        /* Read-only */
        .readonly-value {
            font-family: 'Monaco', 'Consolas', monospace;
            color: #ffc107;
            font-size: 16px;
        }
        
        /* Footer */
        .footer {
            text-align: center;
            padding: 20px;
            color: #666;
            font-size: 12px;
        }
    </style>
</head>
<body>
    <div class="status disconnected" id="status">Disconnected</div>
    <h1>🛠️ Debug Dashboard</h1>
    
    <div id="variables"></div>
    <div id="actions"></div>
    
    <div class="footer">
        Real-time parameter tuning • No reflashing required
    </div>

<script>
    let ws;
    let reconnectTimer;
    const state = {};
    
    function connect() {
        ws = new WebSocket('ws://' + location.hostname + ':81');
        
        ws.onopen = () => {
            document.getElementById('status').className = 'status connected';
            document.getElementById('status').textContent = 'Connected';
            console.log('WebSocket connected');
        };
        
        ws.onclose = () => {
            document.getElementById('status').className = 'status disconnected';
            document.getElementById('status').textContent = 'Disconnected';
            console.log('WebSocket disconnected, reconnecting...');
            reconnectTimer = setTimeout(connect, 2000);
        };
        
        ws.onerror = (err) => {
            console.error('WebSocket error:', err);
            ws.close();
        };
        
        ws.onmessage = (event) => {
            try {
                const data = JSON.parse(event.data);
                if (data.type === 'state') {
                    updateUI(data.variables, data.actions, data.readonly);
                } else if (data.type === 'update') {
                    updateValue(data.name, data.value);
                }
            } catch (e) {
                console.error('Parse error:', e);
            }
        };
    }
    
    function updateUI(variables, actions, readonly) {
        // Build variables section
        let varsHTML = '';
        if (variables && variables.length > 0) {
            varsHTML = '<div class="section"><h2>Variables</h2>';
            for (const v of variables) {
                state[v.name] = v.value;
                varsHTML += buildControl(v);
            }
            varsHTML += '</div>';
        }
        
        // Build readonly section
        if (readonly && readonly.length > 0) {
            varsHTML += '<div class="section"><h2>Monitors</h2>';
            for (const r of readonly) {
                varsHTML += `
                    <div class="control">
                        <span class="control-name">${r.name}</span>
                        <span class="readonly-value" id="ro_${r.name}">${r.value}</span>
                    </div>`;
            }
            varsHTML += '</div>';
        }
        document.getElementById('variables').innerHTML = varsHTML;
        
        // Build actions section
        if (actions && actions.length > 0) {
            let actHTML = '<div class="section"><h2>Actions</h2><div class="actions">';
            for (const a of actions) {
                actHTML += `<button class="action-btn" onclick="doAction('${a}')">${a}</button>`;
            }
            actHTML += '</div></div>';
            document.getElementById('actions').innerHTML = actHTML;
        }
    }
    
    function buildControl(v) {
        let input = '';
        const id = 'ctrl_' + v.name;
        
        switch (v.type) {
            case 'int':
            case 'float':
                const step = v.type === 'float' ? '0.1' : '1';
                input = `
                    <div class="control-input">
                        <input type="range" id="${id}" 
                            min="${v.min}" max="${v.max}" step="${step}" 
                            value="${v.value}"
                            oninput="onChange('${v.name}', this.value, '${v.type}')">
                        <span class="control-value" id="val_${v.name}">${v.value}</span>
                    </div>`;
                break;
                
            case 'bool':
                input = `
                    <div class="control-input">
                        <label class="toggle">
                            <input type="checkbox" id="${id}" 
                                ${v.value ? 'checked' : ''}
                                onchange="onChange('${v.name}', this.checked, 'bool')">
                            <span class="toggle-slider"></span>
                        </label>
                        <span class="control-value" id="val_${v.name}">${v.value ? 'ON' : 'OFF'}</span>
                    </div>`;
                break;
                
            case 'string':
                input = `
                    <div class="control-input">
                        <input type="text" id="${id}" 
                            value="${v.value}" maxlength="${v.max || 64}"
                            onchange="onChange('${v.name}', this.value, 'string')">
                    </div>`;
                break;
        }
        
        return `
            <div class="control">
                <span class="control-name">${v.name}</span>
                ${input}
            </div>`;
    }
    
    function onChange(name, value, type) {
        // Update local display immediately
        const valEl = document.getElementById('val_' + name);
        if (valEl) {
            if (type === 'bool') {
                valEl.textContent = value ? 'ON' : 'OFF';
            } else {
                valEl.textContent = value;
            }
        }
        
        // Send to ESP32
        if (ws && ws.readyState === WebSocket.OPEN) {
            ws.send(JSON.stringify({ cmd: 'set', name: name, value: value }));
        }
    }
    
    function updateValue(name, value) {
        const ctrl = document.getElementById('ctrl_' + name);
        const valEl = document.getElementById('val_' + name);
        const roEl = document.getElementById('ro_' + name);
        
        if (ctrl) {
            if (ctrl.type === 'checkbox') {
                ctrl.checked = value;
                if (valEl) valEl.textContent = value ? 'ON' : 'OFF';
            } else {
                ctrl.value = value;
                if (valEl) valEl.textContent = value;
            }
        }
        if (roEl) {
            roEl.textContent = value;
        }
    }
    
    function doAction(name) {
        if (ws && ws.readyState === WebSocket.OPEN) {
            ws.send(JSON.stringify({ cmd: 'action', name: name }));
        }
    }
    
    // Start connection
    connect();
</script>
</body>
</html>
)rawliteral";

/* ═══════════════════════════════════════════════════════════════════════════
 * SINGLETON
 * ═══════════════════════════════════════════════════════════════════════════ */

DebugDashboard& DebugDashboard::instance() {
    static DebugDashboard inst;
    return inst;
}

DebugDashboard::DebugDashboard()
    : _http_server(nullptr),
      _ws_server(nullptr),
      _port(80),
      _running(false),
      _var_count(0),
      _action_count(0),
      _persist_enabled(false),
      _auto_save(false),
      _nvs_handle(0),
      _last_broadcast(0) {
    memset(_vars, 0, sizeof(_vars));
    memset(_actions, 0, sizeof(_actions));
    memset(_nvs_namespace, 0, sizeof(_nvs_namespace));
}

DebugDashboard::~DebugDashboard() {
    stop();
}

/* ═══════════════════════════════════════════════════════════════════════════
 * LIFECYCLE
 * ═══════════════════════════════════════════════════════════════════════════ */

bool DebugDashboard::begin(uint16_t port) {
    if (_running)
        return true;

    _port = port;

    // Create HTTP server
    _http_server = new WebServer(port);
    _http_server->on("/", HTTP_GET, [this]() { handleRoot(); });
    _http_server->begin();

    // Create WebSocket server on port+1
    _ws_server = new WebSocketsServer(port + 1);
    _ws_server->onEvent([this](uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
        handleWebSocket(num, type, payload, length);
    });
    _ws_server->begin();

    _running = true;

    ESP_LOGI(TAG, "═══════════════════════════════════════════");
    ESP_LOGI(TAG, "  Debug Dashboard started");
    ESP_LOGI(TAG, "  URL: http://%s:%d", WiFi.localIP().toString().c_str(), port);
    ESP_LOGI(TAG, "  Variables: %d   Actions: %d", _var_count, _action_count);
    ESP_LOGI(TAG, "═══════════════════════════════════════════");

    return true;
}

void DebugDashboard::loop() {
    if (!_running)
        return;

    _http_server->handleClient();
    _ws_server->loop();

    // Periodically broadcast state (for read-only values that change)
    if (millis() - _last_broadcast > DASH_UPDATE_INTERVAL_MS) {
        broadcastState();
        _last_broadcast = millis();
    }
}

void DebugDashboard::stop() {
    if (!_running)
        return;

    if (_ws_server) {
        _ws_server->close();
        delete _ws_server;
        _ws_server = nullptr;
    }

    if (_http_server) {
        _http_server->stop();
        delete _http_server;
        _http_server = nullptr;
    }

    if (_nvs_handle) {
        nvs_close(_nvs_handle);
        _nvs_handle = 0;
    }

    _running = false;
    ESP_LOGI(TAG, "Dashboard stopped");
}

/* ═══════════════════════════════════════════════════════════════════════════
 * ADD VARIABLES
 * ═══════════════════════════════════════════════════════════════════════════ */

void DebugDashboard::addInt(const char* name, int* ptr, int minVal, int maxVal) {
    if (_var_count >= DASH_MAX_VARIABLES)
        return;

    DashVariable& v = _vars[_var_count++];
    strncpy(v.name, name, DASH_MAX_NAME_LEN - 1);
    v.type   = VarType::INT;
    v.ptr    = ptr;
    v.minVal = (float)minVal;
    v.maxVal = (float)maxVal;
    v.active = true;
}

void DebugDashboard::addFloat(const char* name, float* ptr, float minVal, float maxVal) {
    if (_var_count >= DASH_MAX_VARIABLES)
        return;

    DashVariable& v = _vars[_var_count++];
    strncpy(v.name, name, DASH_MAX_NAME_LEN - 1);
    v.type   = VarType::FLOAT;
    v.ptr    = ptr;
    v.minVal = minVal;
    v.maxVal = maxVal;
    v.active = true;
}

void DebugDashboard::addBool(const char* name, bool* ptr) {
    if (_var_count >= DASH_MAX_VARIABLES)
        return;

    DashVariable& v = _vars[_var_count++];
    strncpy(v.name, name, DASH_MAX_NAME_LEN - 1);
    v.type   = VarType::BOOL;
    v.ptr    = ptr;
    v.active = true;
}

void DebugDashboard::addString(const char* name, char* ptr, size_t maxLen) {
    if (_var_count >= DASH_MAX_VARIABLES)
        return;

    DashVariable& v = _vars[_var_count++];
    strncpy(v.name, name, DASH_MAX_NAME_LEN - 1);
    v.type   = VarType::STRING;
    v.ptr    = ptr;
    v.maxVal = (float)maxLen;
    v.active = true;
}

void DebugDashboard::addReadOnly(const char* name, std::function<String()> valueFunc) {
    if (_var_count >= DASH_MAX_VARIABLES)
        return;

    DashVariable& v = _vars[_var_count++];
    strncpy(v.name, name, DASH_MAX_NAME_LEN - 1);
    v.type     = VarType::READ_ONLY;
    v.readFunc = valueFunc;
    v.active   = true;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * ADD ACTIONS
 * ═══════════════════════════════════════════════════════════════════════════ */

void DebugDashboard::addAction(const char* name, std::function<void()> callback) {
    if (_action_count >= DASH_MAX_ACTIONS)
        return;

    DashAction& a = _actions[_action_count++];
    strncpy(a.name, name, DASH_MAX_NAME_LEN - 1);
    a.callback = callback;
    a.active   = true;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * PERSISTENCE
 * ═══════════════════════════════════════════════════════════════════════════ */

void DebugDashboard::enablePersistence(const char* nvsNamespace) {
    strncpy(_nvs_namespace, nvsNamespace, sizeof(_nvs_namespace) - 1);

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    err = nvs_open(_nvs_namespace, NVS_READWRITE, &_nvs_handle);
    if (err == ESP_OK) {
        _persist_enabled = true;
        ESP_LOGI(TAG, "Persistence enabled: %s", nvsNamespace);
    } else {
        ESP_LOGE(TAG, "Failed to open NVS: %s", esp_err_to_name(err));
    }
}

void DebugDashboard::saveAll() {
    if (!_persist_enabled)
        return;

    for (int i = 0; i < _var_count; i++) {
        saveSingleVar(&_vars[i]);
    }
    nvs_commit(_nvs_handle);
    ESP_LOGI(TAG, "All variables saved to NVS");
}

void DebugDashboard::saveSingleVar(DashVariable* var) {
    if (!_persist_enabled || !var->active)
        return;

    switch (var->type) {
        case VarType::INT:
            nvs_set_i32(_nvs_handle, var->name, *(int*)var->ptr);
            break;
        case VarType::FLOAT: {
            // Store float as blob
            nvs_set_blob(_nvs_handle, var->name, var->ptr, sizeof(float));
            break;
        }
        case VarType::BOOL:
            nvs_set_u8(_nvs_handle, var->name, *(bool*)var->ptr ? 1 : 0);
            break;
        case VarType::STRING:
            nvs_set_str(_nvs_handle, var->name, (char*)var->ptr);
            break;
        default:
            break;
    }
}

void DebugDashboard::loadAll() {
    if (!_persist_enabled)
        return;

    for (int i = 0; i < _var_count; i++) {
        DashVariable& v = _vars[i];
        if (!v.active)
            continue;

        switch (v.type) {
            case VarType::INT: {
                int32_t val;
                if (nvs_get_i32(_nvs_handle, v.name, &val) == ESP_OK) {
                    *(int*)v.ptr = val;
                }
                break;
            }
            case VarType::FLOAT: {
                size_t len = sizeof(float);
                nvs_get_blob(_nvs_handle, v.name, v.ptr, &len);
                break;
            }
            case VarType::BOOL: {
                uint8_t val;
                if (nvs_get_u8(_nvs_handle, v.name, &val) == ESP_OK) {
                    *(bool*)v.ptr = (val != 0);
                }
                break;
            }
            case VarType::STRING: {
                size_t len = (size_t)v.maxVal;
                nvs_get_str(_nvs_handle, v.name, (char*)v.ptr, &len);
                break;
            }
            default:
                break;
        }
    }
    ESP_LOGI(TAG, "Variables loaded from NVS");
}

void DebugDashboard::setAutoSave(bool enabled) {
    _auto_save = enabled;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * HTTP HANDLERS
 * ═══════════════════════════════════════════════════════════════════════════ */

void DebugDashboard::handleRoot() {
    _http_server->send(200, "text/html", DASHBOARD_HTML);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * WEBSOCKET HANDLERS
 * ═══════════════════════════════════════════════════════════════════════════ */

void DebugDashboard::handleWebSocket(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
    switch (type) {
        case WStype_CONNECTED:
            ESP_LOGI(TAG, "Client %d connected", num);
            // Send initial state
            _ws_server->sendTXT(num, buildStateJSON().c_str());
            break;

        case WStype_DISCONNECTED:
            ESP_LOGI(TAG, "Client %d disconnected", num);
            break;

        case WStype_TEXT:
            processCommand((const char*)payload);
            break;

        default:
            break;
    }
}

void DebugDashboard::processCommand(const char* json) {
    StaticJsonDocument<256> doc;
    DeserializationError err = deserializeJson(doc, json);
    if (err)
        return;

    const char* cmd = doc["cmd"];
    if (!cmd)
        return;

    if (strcmp(cmd, "set") == 0) {
        const char* name = doc["name"];
        if (doc["value"].is<bool>()) {
            setValue(name, doc["value"].as<bool>() ? "true" : "false");
        } else if (doc["value"].is<const char*>()) {
            setValue(name, doc["value"].as<const char*>());
        } else {
            char buf[32];
            if (doc["value"].is<float>()) {
                snprintf(buf, sizeof(buf), "%.2f", doc["value"].as<float>());
            } else {
                snprintf(buf, sizeof(buf), "%d", doc["value"].as<int>());
            }
            setValue(name, buf);
        }
    } else if (strcmp(cmd, "action") == 0) {
        callAction(doc["name"]);
    }
}

void DebugDashboard::setValue(const char* name, const char* value) {
    DashVariable* v = findVar(name);
    if (!v)
        return;

    switch (v->type) {
        case VarType::INT:
            *(int*)v->ptr = atoi(value);
            break;
        case VarType::FLOAT:
            *(float*)v->ptr = atof(value);
            break;
        case VarType::BOOL:
            *(bool*)v->ptr = (strcmp(value, "true") == 0 || strcmp(value, "1") == 0);
            break;
        case VarType::STRING:
            strncpy((char*)v->ptr, value, (size_t)v->maxVal - 1);
            break;
        default:
            return;
    }

    ESP_LOGD(TAG, "Set %s = %s", name, value);

    if (_auto_save) {
        saveSingleVar(v);
        nvs_commit(_nvs_handle);
    }
}

void DebugDashboard::callAction(const char* name) {
    for (int i = 0; i < _action_count; i++) {
        if (_actions[i].active && strcmp(_actions[i].name, name) == 0) {
            ESP_LOGI(TAG, "Action: %s", name);
            if (_actions[i].callback) {
                _actions[i].callback();
            }
            return;
        }
    }
}

DashVariable* DebugDashboard::findVar(const char* name) {
    for (int i = 0; i < _var_count; i++) {
        if (_vars[i].active && strcmp(_vars[i].name, name) == 0) {
            return &_vars[i];
        }
    }
    return nullptr;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * STATE SERIALIZATION
 * ═══════════════════════════════════════════════════════════════════════════ */

String DebugDashboard::buildStateJSON() {
    StaticJsonDocument<2048> doc;
    doc["type"] = "state";

    JsonArray vars     = doc.createNestedArray("variables");
    JsonArray readonly = doc.createNestedArray("readonly");
    JsonArray actions  = doc.createNestedArray("actions");

    for (int i = 0; i < _var_count; i++) {
        DashVariable& v = _vars[i];
        if (!v.active)
            continue;

        if (v.type == VarType::READ_ONLY) {
            JsonObject ro = readonly.createNestedObject();
            ro["name"]    = v.name;
            ro["value"]   = v.readFunc ? v.readFunc() : "";
        } else {
            JsonObject obj = vars.createNestedObject();
            obj["name"]    = v.name;
            obj["min"]     = v.minVal;
            obj["max"]     = v.maxVal;

            switch (v.type) {
                case VarType::INT:
                    obj["type"]  = "int";
                    obj["value"] = *(int*)v.ptr;
                    break;
                case VarType::FLOAT:
                    obj["type"]  = "float";
                    obj["value"] = *(float*)v.ptr;
                    break;
                case VarType::BOOL:
                    obj["type"]  = "bool";
                    obj["value"] = *(bool*)v.ptr;
                    break;
                case VarType::STRING:
                    obj["type"]  = "string";
                    obj["value"] = (char*)v.ptr;
                    break;
                default:
                    break;
            }
        }
    }

    for (int i = 0; i < _action_count; i++) {
        if (_actions[i].active) {
            actions.add(_actions[i].name);
        }
    }

    String output;
    serializeJson(doc, output);
    return output;
}

void DebugDashboard::broadcastState() {
    if (!_ws_server || _ws_server->connectedClients() == 0)
        return;
    _ws_server->broadcastTXT(buildStateJSON().c_str());
}

/* ═══════════════════════════════════════════════════════════════════════════
 * UTILITY
 * ═══════════════════════════════════════════════════════════════════════════ */

String DebugDashboard::getURL() {
    return "http://" + WiFi.localIP().toString() + ":" + String(_port);
}

bool DebugDashboard::hasClients() {
    return _ws_server && _ws_server->connectedClients() > 0;
}
