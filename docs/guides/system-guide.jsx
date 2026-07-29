import { useState, useEffect, useRef } from 'react';

const TOPICS = [
    {
        id: 'overview',
        title: 'System Overview',
        icon: '🏠',
        subtitle: 'The Big Picture',
        sections: [
            {
                heading: 'What is the System Layer?',
                body: `Think of your smart home like a company. The **hardware drivers** are the employees — they know how to do specific jobs (turn on a light, read a temperature). The **wireless layer** is the office phone system — it lets people talk to each other.

But who decides WHAT to do, WHO does it, and WHEN? That's the **system layer**. It's the management team.`,
            },
            {
                heading: 'The 12 Managers',
                body: `Each system component is like a department manager with a specific job:`,
                diagram: `┌─────────────────────────────────────────────────────┐
│                  YOUR SMART HOME                    │
│                                                     │
│  ┌─────────────┐  ┌─────────────┐  ┌────────────┐  │
│  │  Message     │  │  Device     │  │  Config    │  │
│  │  Protocol    │  │  Registry   │  │  Store     │  │
│  │  "the mail"  │  │  "the map"  │  │  "memory"  │  │
│  └─────────────┘  └─────────────┘  └────────────┘  │
│                                                     │
│  ┌─────────────┐  ┌─────────────┐  ┌────────────┐  │
│  │  Room        │  │  Scene      │  │  Scheduler │  │
│  │  Registry    │  │  Engine     │  │  "the      │  │
│  │  "floor plan"│  │  "the rules"│  │   clock"   │  │
│  └─────────────┘  └─────────────┘  └────────────┘  │
│                                                     │
│  ┌─────────────┐  ┌─────────────┐  ┌────────────┐  │
│  │  Auto Pair  │  │  Setup      │  │  Provision │  │
│  │  "handshake"│  │  Wizard     │  │  Portal    │  │
│  │             │  │  "onboard"  │  │  "phone    │  │
│  │             │  │             │  │   setup"   │  │
│  └─────────────┘  └─────────────┘  └────────────┘  │
│                                                     │
│  ┌─────────────┐  ┌─────────────┐  ┌────────────┐  │
│  │  Event      │  │  Notify     │  │  Sleep     │  │
│  │  Logger     │  │  "alerts"   │  │  Manager   │  │
│  │  "diary"    │  │             │  │  "nap time"│  │
│  └─────────────┘  └─────────────┘  └────────────┘  │
└─────────────────────────────────────────────────────┘`,
            },
            {
                heading: 'How They Connect',
                body: `They're not isolated — they talk to each other constantly:

**Message Protocol** uses whatever transport the **Device Registry** registered.
**Room Registry** depends on **Device Registry** to know who's online and **Message Protocol** to send commands.
**Scene Engine** reads from **Device Registry** and sends via **Message Protocol**.
**Scheduler** triggers callbacks that can use any other component.
**Auto Pair** uses **Message Protocol** for pair messages and **Config Store** to remember pairings.
**Setup Wizard** creates entries in **Room Registry** and **Config Store**.

They're all singletons — meaning there's exactly ONE instance of each, accessed like: \`MessageProtocol::instance()\``,
            },
        ],
    },
    {
        id: 'message-protocol',
        title: 'Message Protocol',
        icon: '✉️',
        subtitle: 'How devices talk to each other',
        sections: [
            {
                heading: 'The Analogy',
                body: `Imagine every device in your house speaks a different language — one only knows WiFi, another only knows Bluetooth, another only knows LoRa radio.

The Message Protocol is like a **universal translator + envelope system**. No matter how the message travels, the contents are always the same format. It's like writing a letter — the same letter can go by mail, courier, or email. The words inside don't change.`,
            },
            {
                heading: 'The 32-Byte Packet',
                body: `Every single message in your entire system is exactly **32 bytes**. That's it. Whether it's "turn on the kitchen light" or "the temperature is 23.5°C" — it all fits in 32 bytes.

Why 32? Because it fits inside ALL the wireless protocols:
- ESP-NOW allows up to 250 bytes
- LoRa allows up to 255 bytes
- BLE allows ~20-512 bytes
- UDP allows ~65000 bytes

32 bytes is the sweet spot — small enough for everything, big enough to carry useful data.`,
                diagram: `┌──────────────────────────────────────────────┐
│  THE 32-BYTE ENVELOPE                        │
│                                              │
│  Bytes 0-3    Magic number (0x534D4D53)      │
│               "SMMS" = proof it's ours       │
│                                              │
│  Byte 4       Message type                   │
│               COMMAND / QUERY / STATE / ACK   │
│                                              │
│  Byte 5       Command ID (what to do)        │
│               ON / OFF / SET_LEVEL / etc.     │
│                                              │
│  Bytes 6-7    Sequence number                │
│               So we can match replies         │
│                                              │
│  Bytes 8-13   Source MAC (who sent this)      │
│  Bytes 14-19  Dest MAC (who it's for)         │
│                                              │
│  Byte 20      Payload length (0-10)           │
│  Byte 21      Status/flags                    │
│  Bytes 22-31  Payload (the actual data)       │
│               up to 10 bytes of cargo         │
└──────────────────────────────────────────────┘`,
            },
            {
                heading: 'The 4 Message Types',
                body: `**COMMAND (0x01)** — "Do something"
Controller → Light: "Turn ON" / "Set brightness to 200"

**QUERY (0x02)** — "Tell me something"
Controller → Sensor: "What's your temperature?"

**STATE (0x03)** — "Here's my status"
Sensor → Controller: "Temperature is 23.5°C"
Can be a reply to a query OR unsolicited ("I changed, here's my new state")

**ACK (0x04)** — "Got it"
Light → Controller: "Done, command succeeded" or "Failed, I'm busy"`,
                diagram: `  Controller                    Light
  ┌──────────┐                ┌──────────┐
  │  "Turn   │── COMMAND ───→│ Turns on │
  │   on"    │               │          │
  │          │←── ACK ───────│ "Done!"  │
  └──────────┘                └──────────┘

  Controller                    Sensor
  ┌──────────┐                ┌──────────┐
  │  "Temp?" │── QUERY ─────→│          │
  │          │               │          │
  │  "23.5°" │←── STATE ─────│ "23.5°C" │
  └──────────┘                └──────────┘`,
            },
            {
                heading: 'Command IDs — The Vocabulary',
                body: `Every command has a hex ID. Here are the groups:

**Generic (0x00-0x04):** PING, REBOOT, FACTORY_RESET, IDENTIFY
**On/Off (0x10-0x12):** ON, OFF, TOGGLE
**Level (0x20-0x21):** SET_LEVEL (payload: brightness 0-255), FADE_TO (payload: level + duration)
**Color (0x30-0x31):** SET_RGB (payload: r,g,b), SET_TEMP_K (payload: kelvin value)
**Sensor Queries (0x40-0x43):** GET_TEMPERATURE, GET_HUMIDITY, GET_STATE, GET_BATTERY
**State Reports (0x50-0x54):** REPORT_TEMP, REPORT_HUMIDITY, REPORT_ON_OFF, REPORT_LEVEL, REPORT_BATTERY
**Garage (0x60-0x62):** GARAGE_OPEN, GARAGE_CLOSE, GARAGE_STOP
**Custom (0xF0-0xF2):** For your own future commands`,
            },
            {
                heading: 'Transport Agnostic — The Key Insight',
                body: `The protocol doesn't know or care HOW the message travels. You register "send functions" for each wireless protocol you have:

\`\`\`cpp
msg.registerTransport(TRANSPORT_ESPNOW, espnow_broadcast, espnow_unicast);
msg.registerTransport(TRANSPORT_WIFI, wifi_broadcast, wifi_unicast);
\`\`\`

When you call \`sendCommand()\`, it tries all registered transports. The same 32 bytes go out over ESP-NOW AND WiFi simultaneously. The receiving device calls \`processMessage()\` from whichever transport received it — doesn't matter which one delivered it.

This is why a sensor using only LoRa can still talk to a controller using WiFi — as long as there's a gateway device that bridges both.`,
            },
            {
                heading: 'In Your Code',
                body: `The class is a **singleton** — there's only one message system:

\`\`\`cpp
MessageProtocol& msg = MessageProtocol::instance();
msg.begin();

// Send a command
msg.sendCommand(light_mac, CmdId::ON);

// Send brightness (level goes in payload)
uint8_t level = 200;
msg.sendCommand(light_mac, CmdId::SET_LEVEL, &level, 1);

// Handle incoming commands
msg.setCommandHandler([](CmdId cmd, const uint8_t* payload,
                         uint8_t len, const uint8_t src[6]) {
    if (cmd == CmdId::ON) turnOnLED();
    return AckStatus::OK;  // auto-sends ACK back
});
\`\`\``,
            },
        ],
    },
    {
        id: 'device-registry',
        title: 'Device Registry',
        icon: '📋',
        subtitle: "Who's on the network?",
        sections: [
            {
                heading: 'The Analogy',
                body: `Imagine you walk into a dark room full of people. You can't see anyone. Then everyone starts flashing a name badge every 5 seconds. You start writing down who you see on a clipboard.

If someone stops flashing their badge for 30 seconds, you cross them off — they probably left.

That's the Device Registry. Every device broadcasts "I'm here!" every 5 seconds. Other devices listen and maintain a table of who's on the network.`,
            },
            {
                heading: 'The Heartbeat',
                body: `Every device sends a 32-byte announcement packet on a timer. It contains:

- **MAC address** — unique hardware ID (like a social security number for devices)
- **Role** — what am I? (LIGHT, SENSOR, CONTROLLER, GARAGE, etc.)
- **Name** — human-readable ("Kitchen Light")
- **Transports** — what protocols can I use? (bitmask: WiFi + ESP-NOW + BLE...)
- **Firmware version** — major.minor packed into 2 bytes
- **State flags** — am I online? configured? low battery? in error?

The same packet goes out over ALL registered transports simultaneously.`,
                diagram: `  Kitchen Light              Controller
  ┌──────────┐              ┌──────────┐
  │ Every 5s │              │          │
  │ "I'm a   │─ broadcast ─│ Receives │
  │  LIGHT   │              │ adds to  │
  │  at MAC  │              │ table    │
  │  :A2:F3" │              │          │
  └──────────┘              └──────────┘

  30 seconds without heartbeat?
  → Marked OFFLINE
  → Event callback fires: DEVICE_LEFT`,
            },
            {
                heading: 'The Device Table',
                body: `Each device maintains a table of up to **16 devices**. Every entry tracks:

- **MAC** — unique identifier
- **Role** — CONTROLLER, LIGHT, SENSOR, etc.
- **Name** — "Kitchen Light"
- **Online/Offline** — has it been seen recently?
- **Last seen** — timestamp of last heartbeat
- **Heartbeat count** — how many heartbeats received
- **Transports** — what wireless protocols it supports
- **State flags** — ONLINE, CONFIGURED, OTA_READY, LOW_BATTERY, ERROR

When a new heartbeat comes in, the registry either updates an existing entry or creates a new one (DEVICE_JOINED event).`,
            },
            {
                heading: 'Device Roles',
                body: `Every device declares what it IS. This matters because other components (Room Registry, Scene Engine) need to know what type of device they're dealing with:

**CONTROLLER (0x01)** — the main hub with a display
**LIGHT (0x02)** — dimmable/color light
**SENSOR (0x03)** — temperature, humidity, motion
**SWITCH (0x04)** — physical button/wall switch
**SOCKET (0x05)** — smart outlet with relay
**GATEWAY (0x06)** — protocol bridge (Zigbee↔WiFi)
**CAMERA (0x07)** — video/intercom
**AUDIO (0x08)** — speaker/mic
**GARAGE (0x09)** — garage door controller
**CUSTOM (0xFF)** — your own thing`,
            },
            {
                heading: 'Transport Bitmask',
                body: `A device declares which wireless protocols it supports using a bitmask:

\`\`\`
TRANSPORT_ESPNOW  = 0x01  (bit 0)
TRANSPORT_WIFI    = 0x02  (bit 1)
TRANSPORT_BLE     = 0x04  (bit 2)
TRANSPORT_LORA    = 0x08  (bit 3)
TRANSPORT_ZIGBEE  = 0x10  (bit 4)
\`\`\`

A device with WiFi + ESP-NOW would be: \`0x01 | 0x02 = 0x03\`

This is a **bitmask** — each bit is a yes/no flag. Think of it like checkboxes. You OR (|) them together to combine, and AND (&) to check if one is set.`,
            },
            {
                heading: 'In Your Code',
                body: `\`\`\`cpp
DeviceRegistry& reg = DeviceRegistry::instance();

// Tell the network who I am
DeviceIdentity me;
me.role = DeviceRole::LIGHT;
me.setName("Kitchen Light");
me.transports = TRANSPORT_ESPNOW | TRANSPORT_WIFI;
reg.setSelf(me);

// Get notified when devices appear/disappear
reg.setEventCallback([](const RegistryEventInfo* info) {
    if (info->event == RegistryEvent::DEVICE_JOINED)
        printf("New device: %s\\n", info->device->name);
});

// Start broadcasting (heartbeat every 5s, offline after 30s)
reg.begin(5000, 30000);

// Look up devices
auto* ctrl = reg.findByRole(DeviceRole::CONTROLLER);
auto* light = reg.findByName("Kitchen Light");
uint8_t online = reg.getOnlineCount();
\`\`\``,
            },
        ],
    },
    {
        id: 'config-store',
        title: 'Config Store',
        icon: '💾',
        subtitle: 'Persistent memory that survives reboots',
        sections: [
            {
                heading: 'The Analogy',
                body: `Regular variables in C++ are like writing on a whiteboard — when you turn off the power, everything is erased.

The Config Store is like a **filing cabinet** — you write stuff down, put it in a labeled folder, and it's still there when you come back tomorrow. Even if someone unplugs the device.

Under the hood, it uses ESP-IDF's NVS (Non-Volatile Storage) — a key-value store burned into flash memory.`,
            },
            {
                heading: 'How NVS Works',
                body: `NVS stores data as **key-value pairs** inside **namespaces** (like folders):

Keys are strings up to 15 characters. Values can be integers, strings, booleans, floats, or raw binary blobs. Each device type gets its own namespace so they don't step on each other.

ConfigStore wraps NVS with a cleaner C++ API and adds things NVS doesn't natively support (like floats — stored internally as uint32_t using bitcast).`,
                diagram: `┌──────────────────────────────────────┐
│  NVS Flash                           │
│                                      │
│  Namespace: "smarthome"              │
│  ┌────────────────────────────────┐  │
│  │ dev_name  = "Kitchen Light"   │  │
│  │ dev_role  = 0x02 (LIGHT)      │  │
│  │ group_id  = 1                 │  │
│  │ pair_mac_1= AA:BB:CC:DD:EE:FF│  │
│  │ configured= true              │  │
│  └────────────────────────────────┘  │
│                                      │
│  Namespace: "wifi"                   │
│  ┌────────────────────────────────┐  │
│  │ ssid = "MyHomeWiFi"           │  │
│  │ pass = "secret123"            │  │
│  └────────────────────────────────┘  │
└──────────────────────────────────────┘

  Power off → Power on → Data still there!`,
            },
            {
                heading: 'Standard Keys',
                body: `Your system defines common keys every device uses:

**dev_name** — device name ("Kitchen Light")
**dev_role** — role (uint8_t matching DeviceRole enum)
**group_id** — which room group (0 = ungrouped)
**fw_major / fw_minor** — firmware version
**transports** — bitmask of supported wireless protocols
**heartbeat_ms** — how often to send heartbeats
**pair_mac_1/2/3** — MACs of paired devices (6-byte blobs)
**configured** — bool flag for first-run detection

You can also store your own custom keys alongside these.`,
            },
            {
                heading: 'In Your Code',
                body: `\`\`\`cpp
ConfigStore& cfg = ConfigStore::instance();
cfg.begin();  // opens NVS namespace "smarthome"

// Write
cfg.setString("dev_name", "Kitchen Light");
cfg.setU8("dev_role", (uint8_t)DeviceRole::LIGHT);
cfg.setBool("auto_on", true);
cfg.setFloat("brightness_default", 0.75f);

// Read (with defaults if key doesn't exist)
char name[32];
cfg.getString("dev_name", name, sizeof(name), "Unnamed");
uint8_t role = cfg.getU8("dev_role", 0);
bool autoOn = cfg.getBool("auto_on", false);
float bright = cfg.getFloat("brightness_default", 0.5f);

// Factory reset — erases everything
cfg.eraseAll();

// Get notified when anything changes
cfg.setChangeCallback([](const char* key) {
    printf("Config changed: %s\\n", key);
});
\`\`\``,
            },
        ],
    },
    {
        id: 'room-registry',
        title: 'Room Registry',
        icon: '🏘️',
        subtitle: 'Grouping devices by location',
        sections: [
            {
                heading: 'The Analogy',
                body: `Without rooms, controlling your smart home is like calling each employee by name:
"Turn off John's desk lamp. Turn off Sarah's desk lamp. Turn off Mike's desk lamp."

With rooms, it's: **"Turn off all the lights in the office."**

The Room Registry is the floor plan of your smart home. It knows which devices are in which rooms, so you can control entire rooms at once.`,
            },
            {
                heading: 'The Data Model',
                body: `- Max **8 rooms** (Kitchen, Bedroom, Garage, etc.)
- Max **4 devices per room**
- Devices are identified by their **MAC address**
- Room data is **saved to NVS** so it survives reboots
- The Room Registry talks to the **Device Registry** to look up device details and to the **Message Protocol** to send room-wide commands`,
                diagram: `┌─── Room: "Kitchen" (ID: 0) ──────────┐
│  ┌────────────┐  ┌────────────────┐  │
│  │ Kitchen    │  │ Temp Sensor    │  │
│  │ Light      │  │ DD:EE:FF:...   │  │
│  │ AA:BB:CC:..│  │ SENSOR         │  │
│  │ LIGHT      │  │                │  │
│  └────────────┘  └────────────────┘  │
└──────────────────────────────────────┘

┌─── Room: "Garage" (ID: 2) ───────────┐
│  ┌────────────┐  ┌────────────────┐  │
│  │ Garage Door│  │ Garage Light   │  │
│  │ 44:55:66:..│  │ 77:88:99:...   │  │
│  │ GARAGE     │  │ LIGHT          │  │
│  └────────────┘  └────────────────┘  │
└──────────────────────────────────────┘`,
            },
            {
                heading: 'Room-Wide Commands',
                body: `The killer feature. Instead of sending individual commands:

\`\`\`cpp
// Send OFF to ALL devices in kitchen
rooms.sendToRoom(kitchen, CmdId::OFF);

// Send OFF to only LIGHTS in kitchen (sensor stays)
rooms.sendToRoleInRoom(kitchen, DeviceRole::LIGHT, CmdId::OFF);
\`\`\`

Under the hood, it looks up each device's MAC in the Device Registry, then uses the Message Protocol to send the command to each one.`,
            },
            {
                heading: 'In Your Code',
                body: `\`\`\`cpp
RoomRegistry& rooms = RoomRegistry::instance();
rooms.begin();  // loads from NVS

// Create rooms
int kitchen = rooms.createRoom("Kitchen");
int garage  = rooms.createRoom("Garage");

// Assign devices by MAC
rooms.assignDevice(kitchen, light_mac);
rooms.assignDevice(kitchen, sensor_mac);
rooms.assignDevice(garage, garage_door_mac);

// Queries
rooms.getRoomName(kitchen);          // "Kitchen"
rooms.getDeviceRoom(light_mac);      // 0 (kitchen ID)
rooms.getDeviceCountInRoom(kitchen); // 2

// Room-wide control
rooms.sendToRoom(kitchen, CmdId::OFF);

// Move a device between rooms
rooms.moveDevice(light_mac, garage);

// Save changes to flash
rooms.save();
\`\`\``,
            },
        ],
    },
    {
        id: 'scene-engine',
        title: 'Scene Engine',
        icon: '⚡',
        subtitle: 'IF this THEN that — automation rules',
        sections: [
            {
                heading: 'The Analogy',
                body: `A scene engine is like a **security guard with a checklist**:

"IF the temperature goes above 30°C → turn on the fan"
"IF the motion sensor goes offline → close the garage door (safety)"
"IF the light is off → set garage to closed"

The guard checks the list every few seconds and takes action when a condition is met.`,
            },
            {
                heading: 'Conditions & Actions',
                body: `Every rule has two parts:

**CONDITIONS** (the IF):
- TEMP_ABOVE / TEMP_BELOW — temperature thresholds
- HUMIDITY_ABOVE / HUMIDITY_BELOW — humidity thresholds
- DEVICE_ONLINE / DEVICE_OFFLINE — device presence
- STATE_ON / STATE_OFF — device reporting on/off

**ACTIONS** (the THEN):
- CMD_ON / CMD_OFF / CMD_TOGGLE — basic control
- CMD_LEVEL — set brightness to a value
- GARAGE_OPEN / GARAGE_CLOSE / GARAGE_STOP`,
            },
            {
                heading: 'One-Shot Mode',
                body: `By default, rules are **one-shot** — they fire once and don't fire again until the condition resets.

Without one-shot: "If temp > 30, turn on fan" would fire EVERY evaluation cycle while temp is above 30 — sending hundreds of redundant ON commands.

With one-shot: It fires once. If temp drops below 30 and then rises above again, it fires again. Like a thermostat that clicks on once, not continuously.`,
            },
            {
                heading: 'In Your Code',
                body: `\`\`\`cpp
SceneEngine& scenes = SceneEngine::instance();
scenes.begin();

// If temp > 30 → turn on socket (fan)
scenes.addRule(
    Condition::tempAbove(30.0f),
    Action::cmdOn(DeviceRole::SOCKET),
    "Hot room fan"
);

// If sensor offline → close garage (safety)
scenes.addRule(
    Condition::deviceOffline(DeviceRole::SENSOR),
    Action::garageClose(),
    "Safety close"
);

// In your main loop (call every few seconds):
float currentTemp = 25.5f;
float currentHumidity = 60.0f;
bool lightOn = true;
scenes.evaluate(currentTemp, currentHumidity, lightOn);
\`\`\`

Max 16 rules. Stored in RAM (not NVS yet — could be added).`,
            },
        ],
    },
    {
        id: 'scheduler',
        title: 'Scheduler',
        icon: '⏰',
        subtitle: 'Time-based automation',
        sections: [
            {
                heading: 'The Analogy',
                body: `The Scene Engine reacts to **conditions** (temp > 30).
The Scheduler reacts to **time**.

Think of it as a programmable alarm clock with 16 slots. Some alarms repeat daily, some repeat every N minutes, some go off once and delete themselves.`,
            },
            {
                heading: 'Three Task Types',
                body: `**INTERVAL** — fires every N seconds
"Every 30 minutes, ask the sensors for readings"
No clock needed — just counts time since boot.

**TIME_OF_DAY** — fires at HH:MM daily
"At 22:00, turn off all lights"
Needs NTP sync or manual time set to know the actual time.

**ONE_SHOT** — fires once after a delay, then self-destructs
"In 10 minutes, turn off the socket"
Like a kitchen timer.`,
                diagram: `┌──────────────────────────────────────────┐
│  Scheduler evaluates every ~1 second     │
│                                          │
│  Task 0: INTERVAL  1800s → poll sensors  │
│  Task 1: TIME_OF_DAY  22:00 → lights off │
│  Task 2: ONE_SHOT  in 600s → socket off  │
│  Task 3: INTERVAL  5s → heartbeat        │
│                                          │
│  tick() called from main loop            │
└──────────────────────────────────────────┘`,
            },
            {
                heading: 'The Time Problem',
                body: `ESP32 has no battery-backed real-time clock. When you unplug it, it forgets what time it is.

For **INTERVAL** tasks, this doesn't matter — they just count seconds since boot.

For **TIME_OF_DAY** tasks, you need to tell it the actual time:
- **NTP sync** via WiFi (best — automatic, accurate)
- **Manual set** via web dashboard
- **External RTC** module like DS3231

The scheduler uses a "soft clock": when you call \`setTime(22, 0, 0)\`, it records the current \`esp_timer\` value. Then it calculates current time by adding elapsed microseconds.`,
            },
            {
                heading: 'In Your Code',
                body: `\`\`\`cpp
Scheduler& sched = Scheduler::instance();
sched.begin();

// Every 30 min: poll sensors
sched.addInterval("Poll sensors", 30 * 60, []() {
    auto* s = DeviceRegistry::instance()
              .findByRole(DeviceRole::SENSOR);
    if (s && s->online)
        MessageProtocol::instance()
        .sendQuery(s->mac, CmdId::GET_TEMPERATURE);
});

// At 22:00: lights off
sched.addTimeOfDay("Bedtime", 22, 0, []() {
    RoomRegistry::instance().sendToRoom(0, CmdId::OFF);
});

// One-shot: socket off in 10 min
sched.addOneShot("Socket timer", 600, []() {
    // ...send OFF command
});

// Set current time (after NTP sync)
sched.setTime(14, 30, 0);  // 2:30 PM

// Main loop — call every ~1 second
sched.tick();
\`\`\``,
            },
        ],
    },
    {
        id: 'auto-pair',
        title: 'Auto Pair',
        icon: '🤝',
        subtitle: 'Zero-config device onboarding',
        sections: [
            {
                heading: 'The Analogy',
                body: `You know how AirPods work? You open the case near your iPhone, a popup says "AirPods detected — connect?" and you tap Connect. Done.

Auto Pair does the same thing for your smart home. Power on a new device, the controller sees it and asks you to accept it. No IP addresses, no passwords, no configuration.`,
            },
            {
                heading: 'The Pairing Flow',
                body: `**Device side:**
1. Boots up, checks NVS — not paired yet
2. Starts broadcasting PAIR_REQUEST every few seconds
3. LED blinks fast (searching)
4. Waits for response...

**Controller side:**
1. Receives PAIR_REQUEST
2. Shows popup: "New device: Kitchen Light (LIGHT) — Accept?"
3. User taps Accept
4. Sends PAIR_ACCEPT back to the device

**Device side (continued):**
5. Receives PAIR_ACCEPT
6. Saves controller MAC to NVS
7. LED goes solid (paired!)
8. Normal operation begins`,
                diagram: `  State Machine:

  UNPAIRED ──→ REQUESTING ──→ PAIRED
                    │
                    ↓
                REJECTED ──→ (retry after timeout)

  LED Feedback:
  FAST_BLINK   → searching/requesting
  SLOW_BLINK   → waiting for response
  SOLID_ON     → paired successfully!
  TRIPLE_BLINK → rejected (will retry)`,
            },
            {
                heading: 'Persistence',
                body: `Once paired, the controller's MAC is saved to NVS. Next boot, the device checks NVS first — if a paired MAC exists, it skips the whole pairing flow and goes straight to normal operation.

Calling \`unpair()\` erases the NVS entry and the device goes back to UNPAIRED state on next boot.`,
            },
            {
                heading: 'In Your Code',
                body: `**On the device (light, sensor, etc.):**
\`\`\`cpp
AutoPair& pair = AutoPair::instance();
pair.begin(DeviceRole::LIGHT, "Kitchen Light");

if (pair.isPaired()) {
    // Already paired — normal operation
    const uint8_t* ctrl = pair.getControllerMAC();
} else {
    // Will broadcast until accepted
    // Call pair.update() in your loop
}
\`\`\`

**On the controller:**
\`\`\`cpp
AutoPair& pair = AutoPair::instance();
pair.beginAsController();
pair.setPairRequestCallback([](const PairRequestInfo* info) {
    // Show UI popup with info->name, info->role
    // User decides...
    pair.acceptDevice(info->mac);
    // or pair.rejectDevice(info->mac);
});
\`\`\``,
            },
        ],
    },
    {
        id: 'setup-wizard',
        title: 'Setup Wizard',
        icon: '🧙',
        subtitle: 'First-boot touchscreen setup',
        sections: [
            {
                heading: 'The Analogy',
                body: `Like when you turn on a new phone for the first time — it walks you through language, WiFi, account setup, etc. before you can use it.

The Setup Wizard is the same thing but for your main controller. It runs once on first boot, guides you through everything, then never appears again (unless you factory reset).`,
            },
            {
                heading: 'The Steps',
                body: `**Step 1: Welcome** — "Welcome to Smart Home!" + Start button

**Step 2: Network Setup** — Enter WiFi SSID and password

**Step 3: Scanning** — Shows discovered devices appearing in real time as they send heartbeats

**Step 4: Name Devices** — Give each discovered device a friendly name ("LIGHT at MAC:A2:F3" → "Kitchen Light")

**Step 5: Create Rooms** — Create rooms and drag devices into them

**Step 6: Done** — Summary + Finish button. Saves everything to NVS, sets CONFIGURED=true, reboots into normal mode.`,
                diagram: `  Welcome → Network → Scan → Name → Rooms → Done!
    [1]       [2]      [3]    [4]     [5]     [6]
     →→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→→
     ←←←←←←←←←←←←←←←←←←←←←←←←←←←←←←←←←←←←←←←
              (Back button on each step)`,
            },
            {
                heading: 'LVGL Integration',
                body: `The wizard builds its UI using LVGL (the graphics library on your ILI9341 touchscreen). It creates screens, text areas, buttons, lists, and keyboards — all managed through LVGL objects.

Key detail: the wizard **takes over the entire screen**. Your normal UI code doesn't run until the wizard calls its completion callback. Then you build the normal dashboard.`,
            },
            {
                heading: 'In Your Code',
                body: `\`\`\`cpp
// In app_main():
SetupWizard& wiz = SetupWizard::instance();

if (wiz.needsSetup()) {
    // First boot — run wizard
    wiz.launch([]() {
        // Wizard complete!
        // Now build normal UI...
        buildMainDashboard();
    });
} else {
    // Already configured — skip straight to normal UI
    buildMainDashboard();
}
\`\`\``,
            },
        ],
    },
    {
        id: 'provision-portal',
        title: 'Provision Portal',
        icon: '📱',
        subtitle: 'Phone-based device setup via captive portal',
        sections: [
            {
                heading: 'The Analogy',
                body: `The Setup Wizard is for the main controller (it has a touchscreen). But what about devices with no screen — like a smart light or sensor?

The Provision Portal solves this by turning the device into a **temporary WiFi hotspot**. You connect your phone to it, and a web page automatically pops up where you can configure the device.

It's exactly like hotel WiFi — connect, get redirected to a login page.`,
            },
            {
                heading: 'How It Works',
                body: `1. Device boots, checks NVS — not configured
2. Creates WiFi AP: "SmartHome-A2F3" (last 4 hex of MAC)
3. Starts a web server on 192.168.4.1
4. User connects phone to that WiFi
5. Phone detects "no internet" and auto-opens the config page
6. User enters device name and room
7. Device saves to NVS and reboots into normal mode`,
                diagram: `  Phone                      ESP32
  ┌────────┐                ┌────────────────┐
  │Connect │── WiFi ──────→│ AP: SmartHome- │
  │to WiFi │                │     A2F3       │
  └────────┘                └────────────────┘
       │                           │
       │  auto-redirect            │
       ↓                           ↓
  ┌────────────────────────────────────┐
  │  http://192.168.4.1               │
  │  Configure Your Device            │
  │  Type: LIGHT    MAC: ...A2:F3     │
  │  Name: [_______________]          │
  │  Room: [_______________]          │
  │        [Save & Reboot]            │
  └────────────────────────────────────┘`,
            },
            {
                heading: 'The Captive Portal Trick',
                body: `When your phone connects to WiFi, it pings specific URLs to test internet:
- **Apple:** captive.apple.com
- **Android:** connectivitycheck.gstatic.com
- **Windows:** www.msftconnecttest.com

The ESP32 intercepts ALL HTTP requests and redirects them to 192.168.4.1. The phone sees "no internet" and automatically opens the browser to the config page. The user doesn't even need to type a URL.`,
            },
            {
                heading: 'In Your Code',
                body: `\`\`\`cpp
ProvisionPortal& portal = ProvisionPortal::instance();

if (portal.needsProvisioning()) {
    // Not configured — start captive portal
    // This BLOCKS until user submits the form
    portal.begin(DeviceRole::LIGHT);
    // After submit: saves to NVS, reboots
} else {
    // Already configured
    char name[32];
    portal.getDeviceName(name, sizeof(name));
    // Normal operation...
}
\`\`\``,
            },
        ],
    },
    {
        id: 'event-logger',
        title: 'Event Logger',
        icon: '📝',
        subtitle: 'System-wide event history',
        sections: [
            {
                heading: 'The Analogy',
                body: `Like a security camera that records everything that happens, but instead of video, it records text entries:

"14:23:01 — Kitchen Light joined the network"
"14:23:15 — Command ON sent to Kitchen Light"
"14:25:00 — Temperature sensor reports 28.5°C"
"14:30:00 — WARNING: Sensor offline!"

It keeps the last 64 entries in a ring buffer. When full, the oldest entries get overwritten — like a security tape that records over itself.`,
            },
            {
                heading: 'Ring Buffer',
                body: `A ring buffer is a fixed-size array that wraps around. No dynamic memory allocation, no heap fragmentation — critical on embedded devices.`,
                diagram: `  Write pointer moves forward, wraps at end:

  Index:  0    1    2    3    4    5    6    7
        ┌────┬────┬────┬────┬────┬────┬────┬────┐
        │ E8 │ E9 │E10 │E11 │E12 │E13 │E14 │E15 │
        └────┴────┴────┴────┴────┴────┴────┴────┘
          ↑ oldest              newest ↑
          (next write goes here, overwrites E8)

  64 slots in your code. No malloc. No fragmentation.`,
            },
            {
                heading: 'Severity & Categories',
                body: `Every event has a **severity** and **category**:

**Severity levels:**
DEBUG — noisy dev info
INFO — normal operations
WARN — something unusual
ERROR — something failed
ALERT — needs attention now

**Categories:**
SYSTEM — boot, config
DEVICE — join, leave, state changes
COMMAND — sent/received/acked
SENSOR — readings, thresholds
SCENE — automation rules triggered
PAIRING — pair events
NETWORK — transport issues
SCHEDULER — task fired`,
            },
            {
                heading: 'In Your Code',
                body: `\`\`\`cpp
EventLogger& log = EventLogger::instance();
log.begin();

// Log events
log.info(EventCat::DEVICE, light_mac, "Kitchen Light joined");
log.warn(EventCat::SENSOR, sensor_mac, "Temp exceeded 30C");
log.error(EventCat::COMMAND, light_mac, "TOGGLE failed");

// Query
EventEntry events[10];
log.getRecent(events, 10);           // last 10
log.getByCategory(EventCat::DEVICE, events, 10);
log.getBySeverity(Severity::WARN, events, 10);

// Export as JSON for web dashboard
char json[2048];
log.toJSON(json, sizeof(json), 20);
\`\`\``,
            },
        ],
    },
    {
        id: 'notify',
        title: 'Notify',
        icon: '🔔',
        subtitle: 'Visual alerts on screen and web',
        sections: [
            {
                heading: 'The Analogy',
                body: `The Event Logger writes to a diary. Notify is the **loudspeaker** — it shows popup banners on screen and pushes alerts to the web dashboard.

Think phone notifications: a banner slides in from the top, shows a message for 4 seconds, then disappears. Meanwhile the event is also pushed to any connected web browser via SSE (Server-Sent Events).`,
            },
            {
                heading: 'Notification Types',
                body: `**INFO** (blue) — device joined, command executed
**SUCCESS** (green) — pairing complete, scene triggered
**WARNING** (yellow) — device offline, threshold hit
**ERROR** (red) — command failed, timeout`,
                diagram: `  ┌──────────────────────────────────┐
  │ ┌────────────────────────────┐   │
  │ │ ● Garage Door opened       │ ← slides in
  │ │   2 seconds ago            │   from top
  │ └────────────────────────────┘   │
  │                                  │
  │    Normal screen content         │
  │                                  │
  └──────────────────────────────────┘

  Auto-dismisses after 4 seconds.
  Queue up to 8 notifications.`,
            },
            {
                heading: 'In Your Code',
                body: `\`\`\`cpp
Notify& n = Notify::instance();
n.begin();

// Show notifications
n.info("Kitchen Light joined");
n.success("Pairing complete!");
n.warning("Sensor offline");
n.error("Command failed");

// With device context
n.show(NotifyType::INFO, "Temp: 32C", sensor_mac);

// Configure
n.setDisplayDuration(5000);  // 5 seconds

// Web push for browser dashboard
n.setWebPushCallback(mySSEpush);

// Call in main loop (drives animation + dismiss)
n.update();
\`\`\``,
            },
        ],
    },
    {
        id: 'sleep-manager',
        title: 'Sleep Manager',
        icon: '😴',
        subtitle: 'Battery power management',
        sections: [
            {
                heading: 'The Analogy',
                body: `A battery-powered sensor doesn't need to be awake 24/7. It's like a watchman who wakes up every 30 seconds, checks the temperature, radios it in, then goes back to sleep.

Deep sleep cuts power consumption from **~100mA to ~10μA** — that's 10,000x less power. A coin cell battery that would last 1 hour at full power can last **months** with deep sleep.`,
            },
            {
                heading: 'How Deep Sleep Works',
                body: `Deep sleep shuts down almost everything — CPU, WiFi, RAM. Only the RTC (Real Time Clock) domain stays alive.

**On wake-up, the chip REBOOTS from scratch.** Your \`app_main()\` runs again from the beginning. It's not "resuming" — it's starting over.

But RTC memory survives sleep, so you can store a boot counter to know "this is wake #47" and behave differently on first boot vs wake-from-sleep.`,
                diagram: `  Normal              Deep Sleep
  ┌──────────┐       ┌──────────┐
  │ CPU: ON  │       │ CPU: OFF │
  │ WiFi: ON │ sleep │ WiFi: OFF│
  │ RAM: ON  │──────→│ RAM: OFF │
  │ ~100mA   │       │ ~10µA   │
  └──────────┘       └──────────┘
       ↑                    │
       └── wake (reboot) ───┘

  Typical sensor cycle:
  1. Wake (timer, 30s)
  2. Read sensor      (50ms)
  3. Broadcast reading (200ms)
  4. Sleep again

  Awake: 300ms / 30,000ms = 1% duty cycle
  Battery life: MONTHS on a coin cell`,
            },
            {
                heading: 'Wake Sources',
                body: `**Timer** — wake after N seconds (most common for sensors)
**GPIO (ext0)** — single pin, wake on HIGH or LOW (button press, motion detector)
**GPIO (ext1)** — multiple pins, any can trigger wake
**Touchpad** — capacitive touch can wake the chip

You can combine these: "Wake in 30 seconds OR if someone presses the button."`,
            },
            {
                heading: 'In Your Code',
                body: `\`\`\`cpp
SleepManager& sleep = SleepManager::instance();

// Check why we woke up
if (sleep.isFirstBoot()) {
    // Full initialization — setup WiFi, register, etc.
    fullInit();
} else {
    // Quick wake — just read and send
    quickInit();
}

// Do the work
float temp = readSensor();
broadcastTemperature(temp);

// Set pre-sleep callback (flush data, last heartbeat)
sleep.setPreSleepCallback([]() {
    DeviceRegistry::instance().sendHeartbeat();
});

// Sleep for 30 seconds
// WARNING: this does NOT return — chip reboots on wake
sleep.sleepFor(30);
\`\`\``,
            },
        ],
    },
];

// ─── QUIZZES (keyed by topic id) ─────────────────
const QUIZZES = {
    overview: [
        {
            q: 'What does the system layer do in the smart home ecosystem?',
            options: [
                'Controls individual hardware pins',
                'Manages WHO does WHAT and WHEN — the coordination layer',
                'Handles WiFi connections only',
                'Draws graphics on displays',
            ],
            answer: 1,
            explain:
                'The system layer is the management team — hardware drivers do specific jobs, wireless handles communication, but the system layer coordinates everything.',
        },
        {
            q: 'How do you access a system component like MessageProtocol?',
            options: [
                "Create a new instance with 'new MessageProtocol()'",
                'Import it from a header file and construct it',
                "Call MessageProtocol::instance() — they're all singletons",
                'Pass it as a parameter from main()',
            ],
            answer: 2,
            explain:
                'All system components are singletons — exactly one instance exists, accessed via ::instance(). This prevents duplicate state.',
        },
        {
            q: 'Which component does the Room Registry depend on to send commands?',
            options: ['Sleep Manager', 'Event Logger', 'Message Protocol', 'Setup Wizard'],
            answer: 2,
            explain:
                "Room Registry uses Message Protocol to send commands to devices, and Device Registry to look up who's online.",
        },
    ],
    'message-protocol': [
        {
            q: 'How many bytes is every message packet?',
            options: ['16 bytes', '32 bytes', '64 bytes', '256 bytes'],
            answer: 1,
            explain:
                'Fixed 32 bytes — small enough to fit all wireless protocols (ESP-NOW 250B, LoRa 255B, BLE ~20-512B).',
        },
        {
            q: "What does 'transport agnostic' mean?",
            options: [
                'Only works over WiFi',
                'The packet format changes per wireless protocol',
                'The same 32-byte packet works over ANY wireless protocol',
                'It picks the fastest transport automatically',
            ],
            answer: 2,
            explain:
                "The same bytes go out over ESP-NOW, WiFi, LoRa, BLE — the protocol doesn't know or care how the message travels.",
        },
        {
            q: 'What are the 4 message types?',
            options: [
                'SEND, RECEIVE, ERROR, DONE',
                'COMMAND, QUERY, STATE, ACK',
                'REQUEST, RESPONSE, PING, PONG',
                'ON, OFF, STATUS, CONFIRM',
            ],
            answer: 1,
            explain:
                "COMMAND (do something), QUERY (tell me something), STATE (here's my status), ACK (got it, success/fail).",
        },
        {
            q: "What's the magic number (0x534D4D53) for?",
            options: [
                'Encryption key',
                'Proves the packet is from our system (not random noise)',
                'Firmware version identifier',
                'Device MAC hash',
            ],
            answer: 1,
            explain:
                "The magic number 'SMMS' (SmartMsg) is the first 4 bytes — if it doesn't match, the packet is rejected as garbage.",
        },
        {
            q: 'When you call sendCommand(), what happens with registered transports?',
            options: [
                'It picks the best one',
                'It only uses ESP-NOW',
                'It sends on ALL registered transports simultaneously',
                'It queues them and sends one at a time',
            ],
            answer: 2,
            explain:
                'The message goes out over every registered transport at the same time — redundancy increases reliability.',
        },
    ],
    'device-registry': [
        {
            q: 'What happens if a device stops sending heartbeats for 30 seconds?',
            options: [
                "Nothing — it's still online",
                'The registry deletes it permanently',
                "It's marked as OFFLINE and DEVICE_LEFT event fires",
                'The system reboots',
            ],
            answer: 2,
            explain:
                'After the offline timeout (default 30s), the device is marked offline and the DEVICE_LEFT callback fires.',
        },
        {
            q: 'What is the transport bitmask 0x03?',
            options: ['WiFi only', 'ESP-NOW only', 'ESP-NOW + WiFi', 'BLE + LoRa'],
            answer: 2,
            explain:
                '0x03 = 0x01 (ESP-NOW) | 0x02 (WiFi). Each bit is a flag — OR them together to combine.',
        },
        {
            q: 'How many devices can the registry track?',
            options: ['8', '16', '32', 'Unlimited'],
            answer: 1,
            explain:
                'MAX_DEVICES = 16. Fixed array in RAM — no dynamic allocation on embedded devices.',
        },
        {
            q: 'What does an announcement packet contain?',
            options: [
                'Only the MAC address',
                'MAC, role, name, transports, firmware version, state flags',
                'Just a ping signal',
                'The full device configuration',
            ],
            answer: 1,
            explain:
                '32-byte packet with: magic, MAC, role, transport bitmask, firmware version, state flags, and 16-char name.',
        },
    ],
    'config-store': [
        {
            q: 'What happens to ConfigStore data when you unplug the device?',
            options: [
                "It's lost — RAM is cleared",
                'It survives — stored in NVS flash',
                'It depends on the data type',
                'Only strings survive',
            ],
            answer: 1,
            explain:
                'NVS is Non-Volatile Storage — written to flash memory, survives power cycles and reboots.',
        },
        {
            q: 'Why does ConfigStore store floats as uint32_t internally?',
            options: [
                "Floats aren't useful on ESP32",
                "NVS doesn't natively support float types",
                "It's faster that way",
                'Floats take too much space',
            ],
            answer: 1,
            explain:
                "ESP-IDF's NVS only supports integers, strings, and blobs. Floats are stored via bitcast to uint32_t — same bits, different interpretation.",
        },
        {
            q: 'What does eraseAll() do?',
            options: [
                'Deletes one key',
                'Erases all keys in the namespace — factory reset',
                'Reboots the device',
                'Clears RAM only',
            ],
            answer: 1,
            explain:
                'Erases every key in the current NVS namespace. Used for factory reset — device starts fresh on next boot.',
        },
        {
            q: "What's the max key length in NVS?",
            options: ['8 characters', '15 characters', '32 characters', 'Unlimited'],
            answer: 1,
            explain:
                "NVS keys max out at 15 characters. That's why keys like 'dev_name' are kept short.",
        },
    ],
    'room-registry': [
        {
            q: "What's the max number of rooms and devices per room?",
            options: [
                '4 rooms, 8 devices each',
                '8 rooms, 4 devices each',
                '16 rooms, 16 devices each',
                'Unlimited',
            ],
            answer: 1,
            explain:
                'MAX_ROOMS = 8, MAX_DEVICES_PER_ROOM = 4. Fixed arrays for predictable memory on embedded.',
        },
        {
            q: 'What does sendToRoleInRoom(kitchen, DeviceRole::LIGHT, CmdId::OFF) do?',
            options: [
                'Turns off everything in the kitchen',
                'Turns off only LIGHTS in the kitchen — sensors stay on',
                'Turns off all lights everywhere',
                'Queries lights for their state',
            ],
            answer: 1,
            explain:
                'It filters by both room AND role — only devices matching DeviceRole::LIGHT in the kitchen room get the OFF command.',
        },
        {
            q: 'Where are room assignments stored?',
            options: [
                'Only in RAM',
                'In NVS flash (survives reboots)',
                'On a cloud server',
                "In the controller's display memory",
            ],
            answer: 1,
            explain:
                'rooms.save() writes to NVS. rooms.begin() loads from NVS. Data persists across power cycles.',
        },
    ],
    'scene-engine': [
        {
            q: "What's the difference between Scene Engine and Scheduler?",
            options: [
                "They're the same thing",
                'Scene Engine reacts to CONDITIONS, Scheduler reacts to TIME',
                'Scene Engine is for lights, Scheduler is for sensors',
                'Scheduler is more advanced',
            ],
            answer: 1,
            explain:
                'Scene Engine: IF temp > 30 THEN fan on. Scheduler: AT 22:00 THEN lights off. One is condition-based, the other is time-based.',
        },
        {
            q: "What does 'one-shot mode' prevent?",
            options: [
                'Rules from being deleted',
                'The same rule firing hundreds of times while the condition stays true',
                'Devices from going offline',
                'Multiple rules from existing',
            ],
            answer: 1,
            explain:
                "Without one-shot, 'if temp > 30, fan on' would send ON commands every evaluation cycle. One-shot fires once per condition edge.",
        },
        {
            q: 'How many automation rules can you have?',
            options: ['4', '8', '16', '64'],
            answer: 2,
            explain:
                'MAX_RULES = 16. Stored in RAM, not NVS (though NVS persistence could be added later).',
        },
    ],
    scheduler: [
        {
            q: 'Which task type needs NTP or manual time set to work?',
            options: ['INTERVAL', 'TIME_OF_DAY', 'ONE_SHOT', 'All of them'],
            answer: 1,
            explain:
                'INTERVAL just counts seconds since boot. ONE_SHOT counts a delay. But TIME_OF_DAY needs to know the actual clock time.',
        },
        {
            q: 'What happens to a ONE_SHOT task after it fires?',
            options: ['It repeats', 'It auto-removes itself', 'It pauses', 'It errors'],
            answer: 1,
            explain:
                'One-shot tasks fire once and then self-destruct. Like a kitchen timer — rings once, done.',
        },
        {
            q: 'How does the scheduler track time without a battery-backed RTC?',
            options: [
                "It can't track time at all",
                "Uses esp_timer microseconds as a 'soft clock' from when setTime() was called",
                'Reads from the internet constantly',
                'Uses the display clock',
            ],
            answer: 1,
            explain:
                'When setTime() is called, it records esp_timer value. Current time = base time + elapsed microseconds. Works until the next reboot.',
        },
    ],
    'auto-pair': [
        {
            q: "What's the pairing flow in order?",
            options: [
                'PAIRED → REQUESTING → UNPAIRED',
                'UNPAIRED → REQUESTING → PAIRED (or REJECTED)',
                'REQUESTING → UNPAIRED → PAIRED',
                'PAIRED → UNPAIRED → REQUESTING',
            ],
            answer: 1,
            explain:
                'Device starts UNPAIRED, broadcasts PAIR_REQUEST, either gets ACCEPTED (→ PAIRED) or REJECTED (→ retries after timeout).',
        },
        {
            q: "Where is the paired controller's MAC stored?",
            options: [
                'Only in RAM — lost on reboot',
                'In NVS flash — survives reboots',
                'On the controller only',
                'In a cloud database',
            ],
            answer: 1,
            explain:
                'Saved to NVS. Next boot, device checks NVS first — if paired MAC exists, it skips pairing entirely.',
        },
        {
            q: 'What does FAST_BLINK LED feedback mean?',
            options: [
                'Paired successfully',
                'Searching / broadcasting pair requests',
                'Error occurred',
                'Low battery',
            ],
            answer: 1,
            explain:
                'FAST_BLINK = searching/requesting. SLOW_BLINK = waiting. SOLID_ON = paired. TRIPLE_BLINK = rejected.',
        },
    ],
    'setup-wizard': [
        {
            q: 'When does the Setup Wizard run?',
            options: [
                'Every boot',
                'Only on first boot (CONFIGURED=false in NVS)',
                'When you press a button',
                'Every time WiFi disconnects',
            ],
            answer: 1,
            explain:
                'Checks NVS for CONFIGURED flag. If false (or missing), wizard runs. After completion, sets CONFIGURED=true — never runs again unless factory reset.',
        },
        {
            q: "What happens after the wizard's 'Finish' button is tapped?",
            options: [
                'Nothing — you stay on the wizard',
                'Saves to NVS, sets CONFIGURED=true, calls completion callback to build normal UI',
                'It reboots immediately',
                'Opens a web browser',
            ],
            answer: 1,
            explain:
                'Saves all config to NVS, marks as configured, then calls the done callback where you build your normal dashboard.',
        },
        {
            q: 'Which devices use the Setup Wizard?',
            options: [
                'All devices',
                'Only the main controller (it has a touchscreen)',
                'Only sensors',
                'Only lights',
            ],
            answer: 1,
            explain:
                'The wizard needs a touchscreen (LVGL on ILI9341). Devices without screens use the Provision Portal instead.',
        },
    ],
    'provision-portal': [
        {
            q: 'How does a screenless device get configured?',
            options: [
                "It can't be configured",
                'It becomes a WiFi hotspot and serves a web page to your phone',
                'You have to hardcode settings',
                'Through Bluetooth only',
            ],
            answer: 1,
            explain:
                'Creates a WiFi AP (SmartHome-XXXX), runs a web server, your phone auto-opens the config page via captive portal.',
        },
        {
            q: "What's the captive portal trick?",
            options: [
                'Hacking into the phone',
                'Intercepting connectivity check requests to force-open the config page',
                'Sending a push notification',
                'Using Bluetooth to open a browser',
            ],
            answer: 1,
            explain:
                'Phones ping specific URLs (captive.apple.com, etc.) to test internet. The ESP32 intercepts ALL HTTP and redirects to 192.168.4.1 — phone auto-opens the page.',
        },
        {
            q: 'What IP address is the config page on?',
            options: ['192.168.1.1', '192.168.4.1', '10.0.0.1', '127.0.0.1'],
            answer: 1,
            explain:
                '192.168.4.1 is the default IP for ESP32 soft-AP mode. All devices in AP mode use this address.',
        },
    ],
    'event-logger': [
        {
            q: 'What data structure does the Event Logger use?',
            options: ['Linked list', 'Ring buffer (circular array)', 'Hash map', 'Binary tree'],
            answer: 1,
            explain:
                'Fixed-size ring buffer (64 entries). When full, oldest gets overwritten. No malloc, no fragmentation — ideal for embedded.',
        },
        {
            q: 'What are the 5 severity levels?',
            options: [
                'LOW, MEDIUM, HIGH, CRITICAL, FATAL',
                'DEBUG, INFO, WARN, ERROR, ALERT',
                '1, 2, 3, 4, 5',
                'TRACE, LOG, WARN, EXCEPTION, CRASH',
            ],
            answer: 1,
            explain:
                'DEBUG (noisy), INFO (normal), WARN (unusual), ERROR (failed), ALERT (needs attention now).',
        },
        {
            q: 'Why use a ring buffer instead of a growing list?',
            options: [
                "It's faster to search",
                'Fixed memory — no heap allocation, no fragmentation, predictable on embedded',
                'It stores more data',
                "It's easier to code",
            ],
            answer: 1,
            explain:
                'On ESP32 with limited RAM, dynamic allocation can fragment the heap. Fixed arrays are safe and predictable.',
        },
    ],
    notify: [
        {
            q: "What's the difference between Event Logger and Notify?",
            options: [
                "They're the same",
                'Logger records history silently; Notify shows visible banners + web push',
                'Logger is for errors, Notify is for info',
                'Notify replaces the Logger',
            ],
            answer: 1,
            explain:
                'Logger = diary (silent history). Notify = loudspeaker (visual popups on screen and push to web browsers).',
        },
        {
            q: 'How long does a notification banner stay visible by default?',
            options: ['1 second', '4 seconds', '10 seconds', 'Until dismissed manually'],
            answer: 1,
            explain: 'Default 4000ms (4 seconds). Configurable via setDisplayDuration().',
        },
        {
            q: 'What technology pushes notifications to the web dashboard?',
            options: ['WebSocket', 'SSE (Server-Sent Events)', 'Long polling', 'Email'],
            answer: 1,
            explain:
                'SSE (Server-Sent Events) — a one-way push from server to browser. Set via setWebPushCallback().',
        },
    ],
    'sleep-manager': [
        {
            q: 'What happens when an ESP32 wakes from deep sleep?',
            options: [
                'It resumes where it left off',
                'It does a FULL REBOOT — app_main() runs from scratch',
                'Only WiFi restarts',
                'It stays in low-power mode',
            ],
            answer: 1,
            explain:
                'Deep sleep = full shutdown. Wake = full reboot. Not a resume. But RTC memory survives to track boot count.',
        },
        {
            q: 'How much does deep sleep reduce power consumption?',
            options: ['2x less', '10x less', '100x less', '10,000x less (~100mA to ~10µA)'],
            answer: 3,
            explain:
                "From ~100mA active to ~10µA deep sleep. That's roughly 10,000x reduction — months of battery life.",
        },
        {
            q: 'What survives deep sleep?',
            options: [
                'All RAM',
                'RTC memory only (small area)',
                'WiFi connection',
                'Running tasks',
            ],
            answer: 1,
            explain:
                "Only RTC memory survives. Regular RAM, WiFi, CPU state — all gone. That's why you store boot count in RTC memory.",
        },
        {
            q: "What's a typical sensor duty cycle with 30s sleep?",
            options: ['50% awake', '10% awake', '1% awake (300ms / 30,000ms)', '0.01% awake'],
            answer: 2,
            explain:
                "Wake ~300ms (read + send), sleep 30s. That's 300/30000 = 1% duty cycle. Massive battery savings.",
        },
    ],
};

// ─── STYLES ──────────────────────────────────────
const colors = {
    bg: '#0f1117',
    sidebar: '#161922',
    sidebarHover: '#1e2233',
    sidebarActive: '#252a3a',
    card: '#1a1d2b',
    cardBorder: '#2a2e3f',
    accent: '#6c63ff',
    accentSoft: 'rgba(108,99,255,0.12)',
    text: '#e4e4e7',
    textDim: '#8b8fa3',
    textMuted: '#5a5e73',
    heading: '#f0f0f5',
    codeBg: '#12141e',
    codeBorder: '#2a2e3f',
    diagramBg: '#12141e',
    success: '#34d399',
    warning: '#fbbf24',
    danger: '#f87171',
    info: '#60a5fa',
};

// ─── QUIZ COMPONENT ──────────────────────────────
function Quiz({ questions, topicId }) {
    const [current, setCurrent] = useState(0);
    const [selected, setSelected] = useState(null);
    const [showResult, setShowResult] = useState(false);
    const [score, setScore] = useState(0);
    const [finished, setFinished] = useState(false);
    const [answers, setAnswers] = useState([]);

    useEffect(() => {
        setCurrent(0);
        setSelected(null);
        setShowResult(false);
        setScore(0);
        setFinished(false);
        setAnswers([]);
    }, [topicId]);

    if (!questions || questions.length === 0) return null;

    const q = questions[current];
    const total = questions.length;
    const isCorrect = selected === q.answer;

    const handleSelect = (idx) => {
        if (showResult) return;
        setSelected(idx);
    };

    const handleCheck = () => {
        if (selected === null) return;
        setShowResult(true);
        const correct = selected === q.answer;
        if (correct) setScore((s) => s + 1);
        setAnswers((a) => [...a, { selected, correct: q.answer, isCorrect: correct }]);
    };

    const handleNext = () => {
        if (current < total - 1) {
            setCurrent((c) => c + 1);
            setSelected(null);
            setShowResult(false);
        } else {
            setFinished(true);
        }
    };

    const handleRetry = () => {
        setCurrent(0);
        setSelected(null);
        setShowResult(false);
        setScore(0);
        setFinished(false);
        setAnswers([]);
    };

    if (finished) {
        const pct = Math.round((score / total) * 100);
        const passed = pct >= 70;
        return (
            <div
                style={{
                    background: colors.card,
                    border: `1px solid ${colors.cardBorder}`,
                    borderRadius: 12,
                    padding: 32,
                    marginTop: 48,
                    textAlign: 'center',
                }}
            >
                <div style={{ fontSize: 48, marginBottom: 16 }}>{passed ? '🎉' : '📚'}</div>
                <div
                    style={{
                        fontSize: 22,
                        fontWeight: 700,
                        color: colors.heading,
                        marginBottom: 8,
                    }}
                >
                    {passed ? 'Quiz Passed!' : 'Keep Learning!'}
                </div>
                <div
                    style={{
                        fontSize: 36,
                        fontWeight: 700,
                        color: passed ? colors.success : colors.warning,
                        marginBottom: 8,
                    }}
                >
                    {score}/{total}
                </div>
                <div style={{ fontSize: 14, color: colors.textDim, marginBottom: 24 }}>
                    {pct}% correct{' '}
                    {passed ? '— great understanding!' : '— review the material and try again'}
                </div>
                {/* Answer review */}
                <div style={{ textAlign: 'left', marginBottom: 24 }}>
                    {questions.map((qu, i) => {
                        const a = answers[i];
                        return (
                            <div
                                key={i}
                                style={{
                                    display: 'flex',
                                    alignItems: 'flex-start',
                                    gap: 10,
                                    padding: '8px 0',
                                    borderBottom:
                                        i < total - 1 ? `1px solid ${colors.cardBorder}` : 'none',
                                }}
                            >
                                <span style={{ fontSize: 16, flexShrink: 0, marginTop: 1 }}>
                                    {a && a.isCorrect ? '✅' : '❌'}
                                </span>
                                <div style={{ flex: 1 }}>
                                    <div
                                        style={{
                                            fontSize: 13,
                                            color: colors.text,
                                            marginBottom: 2,
                                        }}
                                    >
                                        {qu.q}
                                    </div>
                                    {a && !a.isCorrect && (
                                        <div style={{ fontSize: 12, color: colors.textDim }}>
                                            Correct: {qu.options[qu.answer]}
                                        </div>
                                    )}
                                </div>
                            </div>
                        );
                    })}
                </div>
                <button
                    onClick={handleRetry}
                    style={{
                        background: colors.accentSoft,
                        border: `1px solid ${colors.accent}`,
                        color: colors.accent,
                        borderRadius: 8,
                        padding: '10px 24px',
                        cursor: 'pointer',
                        fontSize: 14,
                        fontWeight: 600,
                    }}
                >
                    Retry Quiz
                </button>
            </div>
        );
    }

    return (
        <div
            style={{
                background: colors.card,
                border: `1px solid ${colors.cardBorder}`,
                borderRadius: 12,
                padding: 28,
                marginTop: 48,
            }}
        >
            {/* Header */}
            <div
                style={{
                    display: 'flex',
                    justifyContent: 'space-between',
                    alignItems: 'center',
                    marginBottom: 20,
                }}
            >
                <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
                    <span style={{ fontSize: 20 }}>🧪</span>
                    <span style={{ fontSize: 16, fontWeight: 700, color: colors.heading }}>
                        Quiz
                    </span>
                </div>
                <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
                    <span style={{ fontSize: 12, color: colors.textDim }}>
                        Question {current + 1} of {total}
                    </span>
                    {/* Progress dots */}
                    <div style={{ display: 'flex', gap: 4 }}>
                        {questions.map((_, i) => (
                            <div
                                key={i}
                                style={{
                                    width: 8,
                                    height: 8,
                                    borderRadius: '50%',
                                    background:
                                        i < current
                                            ? answers[i]?.isCorrect
                                                ? colors.success
                                                : colors.danger
                                            : i === current
                                              ? colors.accent
                                              : colors.cardBorder,
                                    transition: 'background 0.3s ease',
                                }}
                            />
                        ))}
                    </div>
                </div>
            </div>

            {/* Question */}
            <div
                style={{
                    fontSize: 15,
                    fontWeight: 500,
                    color: colors.heading,
                    marginBottom: 20,
                    lineHeight: 1.5,
                }}
            >
                {q.q}
            </div>

            {/* Options */}
            <div style={{ display: 'flex', flexDirection: 'column', gap: 8, marginBottom: 20 }}>
                {q.options.map((opt, i) => {
                    let bg = colors.codeBg;
                    let border = colors.cardBorder;
                    let textColor = colors.text;
                    if (showResult) {
                        if (i === q.answer) {
                            bg = 'rgba(52,211,153,0.15)';
                            border = colors.success;
                            textColor = colors.success;
                        } else if (i === selected && i !== q.answer) {
                            bg = 'rgba(248,113,113,0.15)';
                            border = colors.danger;
                            textColor = colors.danger;
                        }
                    } else if (i === selected) {
                        bg = colors.accentSoft;
                        border = colors.accent;
                        textColor = colors.accent;
                    }
                    return (
                        <div
                            key={i}
                            onClick={() => handleSelect(i)}
                            style={{
                                padding: '12px 16px',
                                borderRadius: 8,
                                cursor: showResult ? 'default' : 'pointer',
                                background: bg,
                                border: `1px solid ${border}`,
                                transition: 'all 0.15s ease',
                                display: 'flex',
                                alignItems: 'center',
                                gap: 12,
                            }}
                        >
                            <div
                                style={{
                                    width: 24,
                                    height: 24,
                                    borderRadius: '50%',
                                    border: `2px solid ${border}`,
                                    display: 'flex',
                                    alignItems: 'center',
                                    justifyContent: 'center',
                                    flexShrink: 0,
                                    fontSize: 12,
                                    fontWeight: 600,
                                    color: textColor,
                                    background:
                                        showResult && i === q.answer
                                            ? colors.success
                                            : showResult && i === selected && i !== q.answer
                                              ? colors.danger
                                              : i === selected
                                                ? colors.accent
                                                : 'transparent',
                                    ...((showResult && (i === q.answer || i === selected)) ||
                                    i === selected
                                        ? { color: colors.bg }
                                        : {}),
                                }}
                            >
                                {String.fromCharCode(65 + i)}
                            </div>
                            <span style={{ fontSize: 13, color: textColor }}>{opt}</span>
                        </div>
                    );
                })}
            </div>

            {/* Explanation */}
            {showResult && (
                <div
                    style={{
                        padding: '12px 16px',
                        borderRadius: 8,
                        marginBottom: 16,
                        background: isCorrect ? 'rgba(52,211,153,0.08)' : 'rgba(248,113,113,0.08)',
                        borderLeft: `3px solid ${isCorrect ? colors.success : colors.danger}`,
                    }}
                >
                    <div
                        style={{
                            fontSize: 13,
                            fontWeight: 600,
                            color: isCorrect ? colors.success : colors.danger,
                            marginBottom: 4,
                        }}
                    >
                        {isCorrect ? 'Correct!' : 'Not quite'}
                    </div>
                    <div style={{ fontSize: 13, color: colors.textDim, lineHeight: 1.5 }}>
                        {q.explain}
                    </div>
                </div>
            )}

            {/* Actions */}
            <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
                {!showResult ? (
                    <button
                        onClick={handleCheck}
                        disabled={selected === null}
                        style={{
                            background: selected === null ? colors.codeBg : colors.accent,
                            border: `1px solid ${selected === null ? colors.cardBorder : colors.accent}`,
                            color: selected === null ? colors.textMuted : '#fff',
                            borderRadius: 8,
                            padding: '8px 20px',
                            cursor: selected === null ? 'not-allowed' : 'pointer',
                            fontSize: 13,
                            fontWeight: 600,
                        }}
                    >
                        Check Answer
                    </button>
                ) : (
                    <button
                        onClick={handleNext}
                        style={{
                            background: colors.accent,
                            border: `1px solid ${colors.accent}`,
                            color: '#fff',
                            borderRadius: 8,
                            padding: '8px 20px',
                            cursor: 'pointer',
                            fontSize: 13,
                            fontWeight: 600,
                        }}
                    >
                        {current < total - 1 ? 'Next Question →' : 'See Results'}
                    </button>
                )}
            </div>
        </div>
    );
}

function App() {
    const [activeId, setActiveId] = useState('overview');
    const [sidebarOpen, setSidebarOpen] = useState(true);
    const [search, setSearch] = useState('');
    const [progress, setProgress] = useState(() => {
        try {
            return {};
        } catch {
            return {};
        }
    });
    const contentRef = useRef(null);

    const activeTopic = TOPICS.find((t) => t.id === activeId);

    const filteredTopics = TOPICS.filter(
        (t) =>
            t.title.toLowerCase().includes(search.toLowerCase()) ||
            t.subtitle.toLowerCase().includes(search.toLowerCase()),
    );

    const completedCount = Object.values(progress).filter(Boolean).length;
    const totalCount = TOPICS.length;
    const progressPct = Math.round((completedCount / totalCount) * 100);

    const toggleComplete = (id) => {
        setProgress((p) => ({ ...p, [id]: !p[id] }));
    };

    useEffect(() => {
        if (contentRef.current) contentRef.current.scrollTop = 0;
    }, [activeId]);

    const goNext = () => {
        const idx = TOPICS.findIndex((t) => t.id === activeId);
        if (idx < TOPICS.length - 1) setActiveId(TOPICS[idx + 1].id);
    };
    const goPrev = () => {
        const idx = TOPICS.findIndex((t) => t.id === activeId);
        if (idx > 0) setActiveId(TOPICS[idx - 1].id);
    };
    const currentIdx = TOPICS.findIndex((t) => t.id === activeId);

    return (
        <div
            style={{
                display: 'flex',
                height: '100vh',
                background: colors.bg,
                color: colors.text,
                fontFamily: "'Inter', -apple-system, BlinkMacSystemFont, sans-serif",
                overflow: 'hidden',
            }}
        >
            {/* Sidebar */}
            <div
                style={{
                    width: sidebarOpen ? 300 : 0,
                    minWidth: sidebarOpen ? 300 : 0,
                    background: colors.sidebar,
                    borderRight: `1px solid ${colors.cardBorder}`,
                    display: 'flex',
                    flexDirection: 'column',
                    transition: 'all 0.25s ease',
                    overflow: 'hidden',
                }}
            >
                {/* Logo */}
                <div
                    style={{
                        padding: '24px 20px 8px',
                        borderBottom: `1px solid ${colors.cardBorder}`,
                    }}
                >
                    <div
                        style={{
                            fontSize: 13,
                            fontWeight: 700,
                            letterSpacing: 1.5,
                            color: colors.accent,
                            textTransform: 'uppercase',
                            marginBottom: 4,
                        }}
                    >
                        Smart Home Ecosystem
                    </div>
                    <div style={{ fontSize: 20, fontWeight: 700, color: colors.heading }}>
                        System Layer Guide
                    </div>
                    <div
                        style={{
                            fontSize: 12,
                            color: colors.textDim,
                            marginTop: 4,
                            marginBottom: 12,
                        }}
                    >
                        12 core components explained
                    </div>
                    {/* Progress */}
                    <div style={{ marginBottom: 16 }}>
                        <div
                            style={{
                                display: 'flex',
                                justifyContent: 'space-between',
                                fontSize: 11,
                                color: colors.textDim,
                                marginBottom: 6,
                            }}
                        >
                            <span>Progress</span>
                            <span>
                                {completedCount}/{totalCount} ({progressPct}%)
                            </span>
                        </div>
                        <div style={{ height: 4, borderRadius: 2, background: colors.cardBorder }}>
                            <div
                                style={{
                                    height: '100%',
                                    borderRadius: 2,
                                    background: `linear-gradient(90deg, ${colors.accent}, #a78bfa)`,
                                    width: `${progressPct}%`,
                                    transition: 'width 0.4s ease',
                                }}
                            />
                        </div>
                    </div>
                    {/* Search */}
                    <input
                        type="text"
                        placeholder="Search topics..."
                        value={search}
                        onChange={(e) => setSearch(e.target.value)}
                        style={{
                            width: '100%',
                            padding: '8px 12px',
                            background: colors.codeBg,
                            border: `1px solid ${colors.cardBorder}`,
                            borderRadius: 8,
                            color: colors.text,
                            fontSize: 13,
                            outline: 'none',
                            boxSizing: 'border-box',
                            marginBottom: 8,
                        }}
                    />
                </div>
                {/* Nav items */}
                <div style={{ flex: 1, overflowY: 'auto', padding: '8px 8px' }}>
                    {filteredTopics.map((t, i) => {
                        const isActive = t.id === activeId;
                        const isDone = progress[t.id];
                        return (
                            <div
                                key={t.id}
                                onClick={() => setActiveId(t.id)}
                                style={{
                                    display: 'flex',
                                    alignItems: 'center',
                                    gap: 10,
                                    padding: '10px 12px',
                                    borderRadius: 8,
                                    cursor: 'pointer',
                                    background: isActive ? colors.sidebarActive : 'transparent',
                                    borderLeft: isActive
                                        ? `3px solid ${colors.accent}`
                                        : '3px solid transparent',
                                    transition: 'all 0.15s ease',
                                    marginBottom: 2,
                                }}
                            >
                                <span
                                    style={{
                                        fontSize: 18,
                                        width: 28,
                                        textAlign: 'center',
                                        flexShrink: 0,
                                    }}
                                >
                                    {t.icon}
                                </span>
                                <div style={{ flex: 1, minWidth: 0 }}>
                                    <div
                                        style={{
                                            fontSize: 13,
                                            fontWeight: isActive ? 600 : 400,
                                            color: isActive ? colors.heading : colors.text,
                                            whiteSpace: 'nowrap',
                                            overflow: 'hidden',
                                            textOverflow: 'ellipsis',
                                        }}
                                    >
                                        {t.title}
                                    </div>
                                    <div
                                        style={{
                                            fontSize: 11,
                                            color: colors.textMuted,
                                            whiteSpace: 'nowrap',
                                            overflow: 'hidden',
                                            textOverflow: 'ellipsis',
                                        }}
                                    >
                                        {t.subtitle}
                                    </div>
                                </div>
                                {isDone && (
                                    <span
                                        style={{
                                            fontSize: 14,
                                            color: colors.success,
                                            flexShrink: 0,
                                        }}
                                    >
                                        ✓
                                    </span>
                                )}
                            </div>
                        );
                    })}
                </div>
            </div>

            {/* Main Content */}
            <div style={{ flex: 1, display: 'flex', flexDirection: 'column', overflow: 'hidden' }}>
                {/* Top bar */}
                <div
                    style={{
                        display: 'flex',
                        alignItems: 'center',
                        justifyContent: 'space-between',
                        padding: '12px 24px',
                        borderBottom: `1px solid ${colors.cardBorder}`,
                        background: colors.sidebar,
                        minHeight: 48,
                    }}
                >
                    <div style={{ display: 'flex', alignItems: 'center', gap: 12 }}>
                        <button
                            onClick={() => setSidebarOpen(!sidebarOpen)}
                            style={{
                                background: 'none',
                                border: `1px solid ${colors.cardBorder}`,
                                color: colors.textDim,
                                borderRadius: 6,
                                padding: '4px 8px',
                                cursor: 'pointer',
                                fontSize: 16,
                            }}
                        >
                            {sidebarOpen ? '◀' : '▶'}
                        </button>
                        <span style={{ fontSize: 12, color: colors.textMuted }}>
                            {currentIdx + 1} of {TOPICS.length}
                        </span>
                    </div>
                    <div style={{ display: 'flex', gap: 8 }}>
                        <button
                            onClick={goPrev}
                            disabled={currentIdx === 0}
                            style={{
                                background: currentIdx === 0 ? colors.codeBg : colors.card,
                                border: `1px solid ${colors.cardBorder}`,
                                color: currentIdx === 0 ? colors.textMuted : colors.text,
                                borderRadius: 6,
                                padding: '6px 16px',
                                cursor: currentIdx === 0 ? 'not-allowed' : 'pointer',
                                fontSize: 13,
                            }}
                        >
                            ← Prev
                        </button>
                        <button
                            onClick={() => toggleComplete(activeId)}
                            style={{
                                background: progress[activeId] ? colors.success : colors.accentSoft,
                                border: `1px solid ${progress[activeId] ? colors.success : colors.accent}`,
                                color: progress[activeId] ? colors.bg : colors.accent,
                                borderRadius: 6,
                                padding: '6px 16px',
                                cursor: 'pointer',
                                fontSize: 13,
                                fontWeight: 600,
                            }}
                        >
                            {progress[activeId] ? '✓ Learned' : 'Mark as Learned'}
                        </button>
                        <button
                            onClick={goNext}
                            disabled={currentIdx === TOPICS.length - 1}
                            style={{
                                background:
                                    currentIdx === TOPICS.length - 1 ? colors.codeBg : colors.card,
                                border: `1px solid ${colors.cardBorder}`,
                                color:
                                    currentIdx === TOPICS.length - 1
                                        ? colors.textMuted
                                        : colors.text,
                                borderRadius: 6,
                                padding: '6px 16px',
                                cursor:
                                    currentIdx === TOPICS.length - 1 ? 'not-allowed' : 'pointer',
                                fontSize: 13,
                            }}
                        >
                            Next →
                        </button>
                    </div>
                </div>

                {/* Content area */}
                <div
                    ref={contentRef}
                    style={{ flex: 1, overflowY: 'auto', padding: '32px 48px 80px' }}
                >
                    {activeTopic && (
                        <div style={{ maxWidth: 800, margin: '0 auto' }}>
                            {/* Title */}
                            <div style={{ marginBottom: 32 }}>
                                <div style={{ fontSize: 40, marginBottom: 8 }}>
                                    {activeTopic.icon}
                                </div>
                                <h1
                                    style={{
                                        fontSize: 28,
                                        fontWeight: 700,
                                        color: colors.heading,
                                        margin: 0,
                                        marginBottom: 6,
                                    }}
                                >
                                    {activeTopic.title}
                                </h1>
                                <p style={{ fontSize: 15, color: colors.textDim, margin: 0 }}>
                                    {activeTopic.subtitle}
                                </p>
                            </div>

                            {/* Sections */}
                            {activeTopic.sections.map((sec, i) => (
                                <div key={i} style={{ marginBottom: 36 }}>
                                    <h2
                                        style={{
                                            fontSize: 18,
                                            fontWeight: 600,
                                            color: colors.heading,
                                            margin: '0 0 12px 0',
                                            paddingBottom: 8,
                                            borderBottom: `1px solid ${colors.cardBorder}`,
                                        }}
                                    >
                                        {sec.heading}
                                    </h2>
                                    <div
                                        style={{
                                            fontSize: 14,
                                            lineHeight: 1.75,
                                            color: colors.text,
                                        }}
                                    >
                                        {sec.body.split('\n\n').map((para, j) => (
                                            <p key={j} style={{ margin: '0 0 12px 0' }}>
                                                {para
                                                    .split(/(\*\*[^*]+\*\*|`[^`]+`)/)
                                                    .map((part, k) => {
                                                        if (
                                                            part.startsWith('**') &&
                                                            part.endsWith('**')
                                                        )
                                                            return (
                                                                <strong
                                                                    key={k}
                                                                    style={{
                                                                        color: colors.heading,
                                                                        fontWeight: 600,
                                                                    }}
                                                                >
                                                                    {part.slice(2, -2)}
                                                                </strong>
                                                            );
                                                        if (
                                                            part.startsWith('`') &&
                                                            part.endsWith('`')
                                                        )
                                                            return (
                                                                <code
                                                                    key={k}
                                                                    style={{
                                                                        background: colors.codeBg,
                                                                        padding: '2px 6px',
                                                                        borderRadius: 4,
                                                                        fontSize: 12,
                                                                        fontFamily:
                                                                            "'JetBrains Mono', 'Fira Code', monospace",
                                                                        color: '#c084fc',
                                                                        border: `1px solid ${colors.codeBorder}`,
                                                                    }}
                                                                >
                                                                    {part.slice(1, -1)}
                                                                </code>
                                                            );
                                                        return part;
                                                    })}
                                            </p>
                                        ))}
                                    </div>
                                    {sec.diagram && (
                                        <pre
                                            style={{
                                                background: colors.diagramBg,
                                                border: `1px solid ${colors.cardBorder}`,
                                                borderRadius: 10,
                                                padding: 20,
                                                fontSize: 12,
                                                lineHeight: 1.5,
                                                fontFamily:
                                                    "'JetBrains Mono', 'Fira Code', monospace",
                                                color: '#a78bfa',
                                                overflowX: 'auto',
                                                margin: '16px 0',
                                            }}
                                        >
                                            {sec.diagram}
                                        </pre>
                                    )}
                                </div>
                            ))}

                            {/* Quiz */}
                            {QUIZZES[activeTopic.id] && (
                                <Quiz
                                    questions={QUIZZES[activeTopic.id]}
                                    topicId={activeTopic.id}
                                />
                            )}

                            {/* Next topic teaser */}
                            {currentIdx < TOPICS.length - 1 && (
                                <div
                                    onClick={goNext}
                                    style={{
                                        display: 'flex',
                                        alignItems: 'center',
                                        justifyContent: 'space-between',
                                        padding: '16px 20px',
                                        background: colors.accentSoft,
                                        border: `1px solid ${colors.accent}33`,
                                        borderRadius: 10,
                                        cursor: 'pointer',
                                        marginTop: 48,
                                    }}
                                >
                                    <div>
                                        <div
                                            style={{
                                                fontSize: 12,
                                                color: colors.textDim,
                                                marginBottom: 4,
                                            }}
                                        >
                                            Next up
                                        </div>
                                        <div
                                            style={{
                                                fontSize: 15,
                                                fontWeight: 600,
                                                color: colors.heading,
                                            }}
                                        >
                                            {TOPICS[currentIdx + 1].icon}{' '}
                                            {TOPICS[currentIdx + 1].title}
                                        </div>
                                        <div style={{ fontSize: 12, color: colors.textDim }}>
                                            {TOPICS[currentIdx + 1].subtitle}
                                        </div>
                                    </div>
                                    <span style={{ fontSize: 24, color: colors.accent }}>→</span>
                                </div>
                            )}
                        </div>
                    )}
                </div>
            </div>
        </div>
    );
}

export default App;
