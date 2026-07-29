# Smart Home ESP32 Ecosystem — Redesign Plan

**Status:** PARTIALLY IMPLEMENTED — see the table below before trusting any
section of this document.
**Written:** 2026-03-23 · **Status updated:** 2026-07-29
**Philosophy:** Simplify everything. Short UIDs, compact messages, Apple-like discovery, standalone room support, room modes, smart heartbeats.

---

## Implementation status

This was a design document written before any of it was built. Parts are now
real, parts are not, and a few details changed during implementation. Where
this document and the code disagree, **the code is right** and
[`../protocol/PROTOCOL-V2.md`](../protocol/PROTOCOL-V2.md) is the accurate
specification.

| §   | Area                             | Status                     | Notes                                                   |
| --- | -------------------------------- | -------------------------- | ------------------------------------------------------- |
| 1   | Packet format                    | **Built**                  | 22 bytes, not 16 — see the deviations below             |
| 2   | UID system                       | **Built**                  | `components/system/protocol/device_identity.*`          |
| 3   | Device types & function codes    | **Built**                  | `protocol_types.h`                                      |
| 4   | Transport fallback chain         | **Built**                  | `Protocol::send()`, 12 tests                            |
| 5   | Auto-discovery & pairing         | Not built                  | Design still stands                                     |
| 6   | Status heartbeat & suppression   | Partial                    | Registry honours suppression; the sender is not written |
| 7   | Room modes / moods               | Not built                  |                                                         |
| 8   | Standalone room controller       | Not built                  |                                                         |
| 9   | Limits & memory                  | **Built**                  | `registry_limits.h`, with the RAM budget spelled out    |
| 10  | Scene & scheduler changes        | Not built                  |                                                         |
| 11  | Velocity-sensitive encoder       | Not built                  |                                                         |
| 12  | Voice assistant / MQTT / HomeKit | Not built                  |                                                         |
| 13  | Files changed                    | Superseded                 | The real layout differs; see PROTOCOL-V2.md             |
| 15  | Migration strategy               | **Decided**                | No compatibility layer — flash and re-pair              |
| 16  | Security                         | **Built, beyond this doc** | AES-256-GCM, fail-secure; §14.3 called it out of scope  |

### Deviations from this design

Three things changed once it met reality:

1. **The packet is 22 bytes, not 16.** §1's four packet types all start with
   the same bytes and carry no discriminator, so a receiver cannot tell them
   apart — and two of the four are the same length. A `packet_type` and
   `version` byte were added. See
   [ADR 0003](../architecture/decisions/0003-packet-discriminator.md).

2. **Sensor values are float32, not packed bytes.** §3.2 sketched
   `[temp:2, humidity:1, ...]`. v1 already had a live bug from mixing
   fixed-point senders with float receivers, so v2 uses `float32` throughout
   and `params` was sized at 10 bytes to fit two readings. See
   [ADR 0002](../architecture/decisions/0002-float32-sensor-values.md).

3. **Room membership is one-sided.** §2.2 gives both the controller and the
   room a device map. Keeping two in sync is what produced desync bugs in v1,
   so a device knows its room and a room has no list. See
   [ADR 0005](../architecture/decisions/0005-one-sided-room-membership.md).

The §19 review checklist below was answered by building the thing; the
answers are the code.

---

## 1. Packet Format

### 1.1 New MessagePacket (13 bytes minimum, 16 bytes with padding)

```cpp
struct MessagePacket {
  uint8_t magic[2];           // 0-1:   {0xAA, 0x55} (sync bytes)
  uint16_t src_uid;           // 2-3:   Source device UID (2 bytes)
  uint16_t dst_uid;           // 4-5:   Destination device UID (2 bytes)
  uint8_t device_type;        // 6:     Device type code (see section 3)
  uint8_t function_code;      // 7:     Function code for that device type
  uint8_t seq_id;             // 8:     Sequence ID for ACK matching
  uint8_t param_len;          // 9:     Length of parameters (0-6 bytes)
  uint8_t params[6];          // 10-15: Parameters (varies by function)
  // Total: 16 bytes (padded for alignment)
};
```

**Field Notes:**

- `magic[2]`: Always {0xAA, 0x55}. Transport layer may add its own framing.
- `src_uid` & `dst_uid`: 2 bytes each. UIDs 0x0000 is reserved (broadcast). 0x0001–0xFFFF valid.
- `device_type`: Enum value (0–255). See section 3.1.
- `function_code`: Enum value (0–255), specific to device_type. Examples: LIGHT_ON=0x01, LIGHT_OFF=0x02, LIGHT_SET_BRIGHTNESS=0x03, etc.
- `seq_id`: Increments per message from a source. Used to match ACKs. Wraps at 256.
- `param_len`: How many bytes in `params[]` are valid (0–6).
- `params[6]`: Device-specific payload. Compact encoding: brightness as 1 byte (0–100%), RGB as 3 bytes, color temp as 1 byte (0–100 = 2700K–6500K), etc.

**Example: Turn on kitchen light at 65% brightness**

```
src_uid:      0x0001  (Main Controller)
dst_uid:      0x0042  (Kitchen Light)
device_type:  0x01    (LIGHT)
function_code:0x03    (SET_BRIGHTNESS)
seq_id:       0x42
param_len:    1
params[0]:    65      (brightness %)
```

---

### 1.2 Acknowledgment Packet (7 bytes)

```cpp
struct AckPacket {
  uint8_t magic[2];           // 0-1:   {0xAA, 0x55}
  uint16_t src_uid;           // 2-3:   UID of ACK sender
  uint16_t dst_uid;           // 4-5:   UID of ACK recipient
  uint8_t seq_id;             // 6:     Matches the seq_id of the original message
  // Total: 7 bytes
};
```

---

### 1.3 Announcement/Registration Packet (22 bytes)

Sent by a device during initial power-up or when joining a room controller.

```cpp
struct AnnouncementPacket {
  uint8_t magic[2];           // 0-1:   {0xAA, 0x55}
  uint16_t uid;               // 2-3:   Device UID (may be 0x0000 if unassigned)
  uint8_t device_type;        // 4:     Device type code
  uint8_t supported_transports; // 5:   Bitmask: bit0=ESP-NOW, bit1=BLE, bit2=WiFi, bit3=LoRa, bit4=Zigbee
  uint16_t fw_version;        // 6-7:   Firmware version (e.g., 0x0102 = 1.2)
  uint8_t hw_revision;        // 8:     Hardware revision
  uint8_t state_flags;        // 9:     Device state (offline/online/pairing)
  uint8_t capabilities;       // 10:    Bitmask of supported functions
  uint8_t max_param_len;      // 11:    Maximum parameter length this device can handle
  uint8_t reserved[10];       // 12-21: Reserved for future use
  // Total: 22 bytes
};
```

**Field Notes:**

- `uid`: 0x0000 means unassigned; device is in pairing mode.
- `supported_transports`: Bitmask allows room controller to skip unsupported transports during fallback.
- `capabilities`: Not a full enum; acts as a feature flag for advanced functions.
- `state_flags`: Values like OFFLINE=0x00, ONLINE=0x01, PAIRING=0x02, LOW_BATTERY=0x04, ERROR=0x08.

---

### 1.4 Heartbeat Packet (8 bytes)

Sent every 2 minutes by active devices (see section 6).

```cpp
struct HeartbeatPacket {
  uint8_t magic[2];           // 0-1:   {0xAA, 0x55}
  uint16_t src_uid;           // 2-3:   Device sending heartbeat
  uint8_t packet_type;        // 4:     0x10 (HEARTBEAT type)
  uint8_t status_flags;       // 5:     Device health/state: ONLINE=0x01, LOW_BATT=0x02, ERROR=0x04
  uint8_t seq_id;             // 6:     Sequence ID for matching ACK
  uint8_t reserved;           // 7:     Padding/reserved
  // Total: 8 bytes
  // Optional: followed by device-specific status (e.g., 1–6 bytes: brightness, temp reading, etc.)
};
```

---

## 2. UID System

### 2.1 UID Assignment & Scope

Every device in the ecosystem gets a **2-byte UID** (0x0001–0xFFFF; 0x0000 reserved for broadcast).

- **Main Controller:** Maintains a mapping table: `room_uid(2) + device_uid(2) + device_type(1)`.
- **Room Controller:** Maintains a mapping table: `device_uid(2) + device_type(1)` (doesn't need room UID since it's the authority for one room).
- **Device:** Stores its own UID in NVS.

**UID Assignment Strategy:**

1. User manually assigns during pairing (e.g., "0x0042"), or
2. System auto-assigns: 0x0001–0x00FF reserved for main controller, 0x0100–0xFFFF for other devices.
3. UIDs MUST be globally unique within the ecosystem.

---

### 2.2 Data Structures

**Main Controller UID→Device Mapping**

```cpp
struct MainControllerDeviceMap {
  uint16_t device_uid;        // UID of device
  uint16_t room_uid;          // UID of room controller (or 0xFFFF if standalone)
  uint8_t device_type;        // Device type code
  char device_name[32];       // Optional: "Kitchen Light", "Bedroom Sensor", etc.
  uint8_t default_transport;  // Last successful transport (0=ESP-NOW, 1=BLE, 2=WiFi, 3=LoRa, 4=Zigbee)
  uint16_t last_seen_ms;      // Timestamp of last communication
};

// Storage: NVS hash map or RAM array
// Max devices: See section 9 (Limits)
```

**Room Controller Device Map**

```cpp
struct RoomControllerDeviceMap {
  uint16_t device_uid;        // UID of device
  uint8_t device_type;        // Device type code
  char device_name[32];       // Optional: user-assigned name
  uint8_t default_transport;  // Last successful transport
  uint16_t last_seen_ms;      // Timestamp
};

// Storage: NVS hash map or RAM array
```

**Device Local Storage**

```cpp
// In NVS:
// Key: "DEVICE_UID"       Value: uint16_t (2 bytes)
// Key: "DEVICE_TYPE"      Value: uint8_t (1 byte)
// Key: "DEVICE_NAME"      Value: string (up to 31 chars)
// Key: "ROOM_UID"         Value: uint16_t (2 bytes) — room controller's UID, or 0xFFFF if none
// Key: "MAIN_CTRL_UID"    Value: uint16_t (2 bytes) — main controller's UID, or 0xFFFF if none
// Key: "DEFAULT_TRANSPORT" Value: uint8_t
```

---

### 2.3 UID Resolution

When a message arrives at any device:

1. Parse `src_uid` from the packet.
2. Look up in local device map (controller/room_controller have tables; regular device just checks if it's the recipient).
3. If UID not found, request the main controller (or room controller if standalone) to resolve the UID.

---

## 3. Device Type Codes & Function API

### 3.1 Device Type Enum

```cpp
enum DeviceType : uint8_t {
  LIGHT           = 0x01,
  SENSOR          = 0x02,
  SWITCH          = 0x03,
  OUTLET          = 0x04,
  THERMOSTAT      = 0x05,
  GARAGE_DOOR     = 0x06,
  LOCK            = 0x07,
  CAMERA          = 0x08,
  SPEAKER         = 0x09,
  BLINDS          = 0x0A,
  FAN             = 0x0B,
  HEATER          = 0x0C,
  HUMIDIFIER      = 0x0D,
  ROOM_CONTROLLER = 0xFE,
  MAIN_CONTROLLER = 0xFF,
};
```

---

### 3.2 Function Codes by Device Type

Each device type has a set of function codes. Controllers know these and validate commands.

**LIGHT (0x01)**

```cpp
enum LightFunction : uint8_t {
  ON                = 0x01,
  OFF               = 0x02,
  SET_BRIGHTNESS    = 0x03,  // param[0] = 0–100 (%)
  SET_RGB           = 0x04,  // param[0..2] = R, G, B (0–255 each)
  SET_COLOR_TEMP    = 0x05,  // param[0] = 0–100 (0=2700K, 100=6500K)
  TOGGLE            = 0x06,
  SET_LEVEL_RGB     = 0x07,  // param[0] = brightness, param[1..3] = RGB
  QUERY_STATE       = 0xF0,  // Request current state
  STATE_RESPONSE    = 0xF1,  // Response to QUERY_STATE
};
// Status response (6 bytes): [on/off:1, brightness:1, r:1, g:1, b:1, color_temp:1]
```

**SENSOR (0x02)**

```cpp
enum SensorFunction : uint8_t {
  READ_TEMPERATURE  = 0x01,
  READ_HUMIDITY     = 0x02,
  READ_MOTION       = 0x03,
  READ_LIGHT_LEVEL  = 0x04,
  READ_CO2          = 0x05,
  READ_PRESSURE     = 0x06,
  QUERY_ALL         = 0xF0,  // Request all sensor readings
  DATA_RESPONSE     = 0xF1,  // Response with all readings
};
// Data response: device-specific, e.g., [temp:2 bytes, humidity:1, motion:1, light:1, ...]
```

**SWITCH (0x03)**

```cpp
enum SwitchFunction : uint8_t {
  ON                = 0x01,
  OFF               = 0x02,
  TOGGLE            = 0x03,
  QUERY_STATE       = 0xF0,
  STATE_RESPONSE    = 0xF1,
};
// State response (1 byte): [on/off:1]
```

**OUTLET (0x04)**

```cpp
enum OutletFunction : uint8_t {
  ON                = 0x01,
  OFF               = 0x02,
  TOGGLE            = 0x03,
  READ_POWER        = 0x04,  // Get current wattage
  QUERY_STATE       = 0xF0,
  STATE_RESPONSE    = 0xF1,
};
// State response (3 bytes): [on/off:1, power_watts:2]
```

**THERMOSTAT (0x05)**

```cpp
enum ThermostatFunction : uint8_t {
  SET_SETPOINT      = 0x01,  // param[0] = temp (17–30°C as offset from 17)
  SET_MODE          = 0x02,  // param[0] = mode (HEAT=0, COOL=1, AUTO=2, OFF=3)
  QUERY_STATE       = 0xF0,
  STATE_RESPONSE    = 0xF1,
};
// State response (4 bytes): [setpoint:1, mode:1, current_temp:1, humidity:1]
```

**GARAGE_DOOR (0x06)**

```cpp
enum GarageDoorFunction : uint8_t {
  OPEN              = 0x01,
  CLOSE             = 0x02,
  STOP              = 0x03,
  QUERY_STATE       = 0xF0,
  STATE_RESPONSE    = 0xF1,
};
// State response (2 bytes): [position_0_to_100:1, is_moving:1]
```

**LOCK (0x07)**

```cpp
enum LockFunction : uint8_t {
  LOCK              = 0x01,
  UNLOCK            = 0x02,
  QUERY_STATE       = 0xF0,
  STATE_RESPONSE    = 0xF1,
};
// State response (2 bytes): [is_locked:1, battery_percent:1]
```

**CAMERA (0x08)** — Similar pattern (ON, OFF, QUERY_STATE, etc.)

**SPEAKER (0x09)**

```cpp
enum SpeakerFunction : uint8_t {
  PLAY              = 0x01,  // param[0..3] = audio ID or URL index
  STOP              = 0x02,
  SET_VOLUME        = 0x03,  // param[0] = volume (0–100)
  QUERY_STATE       = 0xF0,
  STATE_RESPONSE    = 0xF1,
};
```

**BLINDS (0x0A)**

```cpp
enum BlindsFunction : uint8_t {
  OPEN              = 0x01,
  CLOSE             = 0x02,
  SET_POSITION      = 0x03,  // param[0] = 0–100 (%)
  QUERY_STATE       = 0xF0,
  STATE_RESPONSE    = 0xF1,
};
```

**FAN (0x0B), HEATER (0x0C), HUMIDIFIER (0x0D)** — Similar patterns.

---

### 3.3 Example: Encoding a Command

**Scenario:** Main Controller (0x0001) sends "set Kitchen Light (0x0042) to 65% brightness."

```cpp
MessagePacket msg = {
  magic:        {0xAA, 0x55},
  src_uid:      0x0001,           // Main Controller
  dst_uid:      0x0042,           // Kitchen Light
  device_type:  0x01,             // LIGHT
  function_code:0x03,             // SET_BRIGHTNESS
  seq_id:       42,               // Sequence number
  param_len:    1,
  params[0]:    65,               // 65%
};
// Total: 16 bytes
```

---

## 4. Transport Fallback Chain

### 4.1 Algorithm

When a device needs to send a message to another device, it attempts transports in this order:

1. **Use default transport** (from last successful communication) with 3-second timeout.
    - If ACK received → success, done.
    - If timeout → fallback to step 2.

2. **Try supported transports in priority order:**
    - ESP-NOW (transport_id=0) — 3 sec timeout
    - Bluetooth/BLE (transport_id=1) — 3 sec timeout
    - WiFi (transport_id=2) — 3 sec timeout
    - LoRa (transport_id=3) — 3 sec timeout
    - Zigbee (transport_id=4) — 3 sec timeout

3. **Skip unsupported transports:**
    - Check device's `supported_transports` bitmask (from announcement or cached registry).
    - Only try transports with bit set.

4. **Max 5 attempts total:**
    - If all 5 supported transports fail, mark device as offline and notify.

5. **Update default transport:**
    - When a message succeeds via a transport, save that transport as the device's default.

### 4.2 Pseudocode

```cpp
bool send_with_fallback(MessagePacket msg, uint16_t dst_uid, uint8_t max_retries = 5) {
  DeviceInfo device = lookup_device(dst_uid);
  uint8_t supported = device.supported_transports;

  // Try default transport first
  if (is_transport_supported(device.default_transport, supported)) {
    if (try_send(msg, device.default_transport, timeout_ms=3000)) {
      return true;  // Success
    }
  }

  // Try fallback chain
  uint8_t attempts = 0;
  for (uint8_t transport = 0; transport < 5 && attempts < max_retries; transport++) {
    if (!is_transport_supported(transport, supported)) continue;

    if (try_send(msg, transport, timeout_ms=3000)) {
      device.default_transport = transport;  // Update default
      save_device_registry(device);
      return true;
    }
    attempts++;
  }

  // All transports failed
  mark_device_offline(dst_uid);
  notify_user("Device unreachable");
  return false;
}

bool try_send(MessagePacket msg, uint8_t transport, uint32_t timeout_ms) {
  uint32_t start_ms = millis();
  uint8_t seq_id = msg.seq_id;

  // Serialize and send packet via transport layer
  transport_send(transport, msg);

  // Wait for ACK
  while (millis() - start_ms < timeout_ms) {
    if (ack_queue.has(seq_id)) {
      ack_queue.consume(seq_id);
      return true;
    }
    delay(10);
  }
  return false;
}
```

### 4.3 Storage

```cpp
struct DeviceTransportInfo {
  uint16_t device_uid;
  uint8_t default_transport;          // Last successful transport (0–4)
  uint8_t supported_transports;       // Bitmask from announcement
  uint32_t last_communication_ms;
};
```

---

## 5. Auto-Discovery & Pairing Flow

### 5.1 Apple-Like User Experience

Goal: New device power-on → automatic discovery → user prompt → room assignment → UID creation → naming → done.

### 5.2 Step-by-Step Flow

**Step 1: Device Powers Up**

- Device sends **AnnouncementPacket** with `uid=0x0000` (unassigned), device_type set, `state_flags=PAIRING`.
- Device listens on all transports simultaneously.

**Step 2: Controller Detects**

- Main Controller (or Room Controller if device is in-range) receives announcement.
- Extracts device_type, supported_transports, fw_version.

**Step 3: User Notification**

- Controller notifies user UI: "New device found: LIGHT (v1.2). Is this your device?"
- UI shows: Yes / No / Ignore.

**Step 4a: User Confirms (Yes)**

- UI shows: "Which room? [Dropdown of rooms or 'Create New Room']"
- User selects room.

**Step 4b: User Cancels (No/Ignore)**

- Controller marks device as ignored.
- Device continues announcing; user can redo later.

**Step 5: Room Selected**

- UI shows: "Assign a UID (or auto-assign): [0x0042] → [Device Name]"
- User can type custom UID or accept auto-assignment.
- User can name device: "Kitchen Light" or accept default.

**Step 6: Pairing Command Sent**

- Main Controller sends a **PAIR_DEVICE** message to device:

```cpp
struct PairDeviceCommand {
  uint8_t magic[2];           // {0xAA, 0x55}
  uint16_t src_uid;           // Main Controller UID
  uint16_t dst_uid;           // 0x0000 (broadcast to unassigned)
  uint8_t device_type;        // Must match device's type
  uint8_t function_code;      // 0xFE (PAIR)
  uint8_t seq_id;
  uint8_t param_len;          // 4
  uint8_t params[6];          // [new_uid_low, new_uid_high, room_uid_low, room_uid_high]
};
// Optional extended version includes device name (up to 31 chars) in a separate packet.
```

**Step 7: Device Stores UID**

- Device receives PAIR_DEVICE, validates device_type match.
- Stores in NVS:
    - `DEVICE_UID = new_uid`
    - `ROOM_UID = room_uid`
    - `DEVICE_NAME = user_name`
- Device sends **ACK** back.

**Step 8: Controller Stores Mapping**

- Main Controller stores entry in device registry:
    - `device_uid, room_uid, device_type, device_name, default_transport=last_used`
- Controller notifies Room Controller (if not main) about new device.

**Step 9: Device Changes State**

- Device stops announcing (ends pairing mode).
- Device starts **STATUS_HEARTBEAT** every 2 minutes.
- Device is now ready for commands.

### 5.3 Data Structures

```cpp
// In Main Controller NVS:
// Key: "PAIRING_QUEUE"  (ring buffer, max 8 devices)
struct PairingCandidate {
  uint16_t src_uid;           // Always 0x0000 (unassigned)mm
  uint8_t device_type;
  uint8_t supported_transports;
  uint16_t fw_version;
  uint32_t discovery_time_ms;
  uint8_t state;              // WAITING_USER_CONFIRMATION, WAITING_ROOM_SELECTION, etc.
};
```

---

## 6. Status Heartbeat

### 6.1 2-Minute Heartbeat with Duplicate Suppression

Every active device sends a **STATUS_HEARTBEAT** every 2 minutes, but with smart suppression:

**Rule:** If the same status is sent **5 times in a row** (i.e., 10 minutes with no change), **STOP sending** until:

- Status changes, OR
- User interacts with device, OR
- Controller sends "wake-up poll" (see section 6.3).

### 6.2 Status Payload Format

```cpp
struct StatusHeartbeat {
  uint8_t magic[2];           // {0xAA, 0x55}
  uint16_t src_uid;           // Device sending heartbeat
  uint8_t packet_type;        // 0x10 (HEARTBEAT)
  uint8_t status_flags;       // ONLINE=0x01, LOW_BATTERY=0x02, ERROR=0x04
  uint8_t seq_id;
  uint8_t device_type;        // Redundant but useful for filtering

  // Device-specific status (packed, varies by device_type)
  // Example for LIGHT: [is_on:1, brightness:1, rgb:3, color_temp:1] = 6 bytes
  // Example for SENSOR: [temperature:2, humidity:1, motion:1, light_level:1] = 5 bytes
  uint8_t status_data[6];     // Variable length, up to 6 bytes
};
// Total: ~15 bytes (varies by device_type)
```

**Status Data Examples:**

| Device Type | Status Data (bytes)                                            |
| ----------- | -------------------------------------------------------------- |
| LIGHT       | [is_on:1, brightness:1, rgb:3, color_temp:1]                   |
| SENSOR      | [temp_high:1, temp_low:1, humidity:1, motion:1, light_level:1] |
| SWITCH      | [is_on:1]                                                      |
| OUTLET      | [is_on:1, power_high:1, power_low:1]                           |
| THERMOSTAT  | [current_temp:1, setpoint:1, mode:1, humidity:1]               |
| LOCK        | [is_locked:1, battery:1]                                       |

### 6.3 Duplicate Suppression Logic

```cpp
struct HeartbeatTracker {
  uint16_t device_uid;
  uint32_t last_status_data_hash;  // CRC32 or simple hash of status_data
  uint8_t consecutive_identical;   // Count of consecutive identical hashes
  uint32_t last_heartbeat_ms;
};

void on_heartbeat_received(StatusHeartbeat hb) {
  tracker = lookup_tracker(hb.src_uid);

  uint32_t data_hash = crc32(hb.status_data, hb.status_data_len);

  if (data_hash == tracker.last_status_data_hash) {
    tracker.consecutive_identical++;
    if (tracker.consecutive_identical >= 5) {
      // Status unchanged for 10 minutes; device can stop sending
      send_command(hb.src_uid, SUPPRESS_HEARTBEAT);  // Tell device to stop
      tracker.suppressed = true;
    }
  } else {
    // Status changed; reset counter
    tracker.consecutive_identical = 1;
    tracker.last_status_data_hash = data_hash;
  }

  tracker.last_heartbeat_ms = millis();
}
```

### 6.4 Wake-Up Poll ("Are You Awake?")

When user opens the controller UI, send a quick wake-up poll to all devices:

```cpp
void poll_all_devices_awake() {
  // Broadcast a WAKE_UP_POLL message
  MessagePacket msg = {
    magic:        {0xAA, 0x55},
    src_uid:      MAIN_CONTROLLER_UID,
    dst_uid:      0x0000,              // Broadcast
    device_type:  0xFF,                // MAIN_CONTROLLER
    function_code:0xFA,                // WAKE_UP_POLL
    param_len:    0,
  };

  // Each device responds with a SHORT ACK (not full status)
  // This re-activates heartbeats if they were suppressed.
}
```

Devices receiving a WAKE_UP_POLL:

- If suppressed, restart 2-minute heartbeat immediately.
- Send an ACK to main controller.

---

## 7. Room Modes/Moods

### 7.1 Mode Definition

A **Mode** (or "Mood") is a named set of device states for a room, plus a set of overrides.

```cpp
struct RoomMode {
  uint16_t mode_id;                   // Unique within room (e.g., 0x01 = "Outside", 0x02 = "Sleep")
  char mode_name[32];                 // "Outside", "Sleep", "Movie Night", etc.

  // Device-specific state when mode is active
  struct {
    uint16_t device_uid;
    uint8_t device_type;
    uint8_t target_state[6];          // Compact state: [on/off, brightness, rgb, etc.]
  } device_states[MAX_DEVICES];       // Max 256 device entries per mode
  uint8_t device_state_count;

  // Mode metadata
  uint8_t is_default;                 // Is this room's default mode?
  uint32_t created_at;                // Timestamp
};

// Storage: Per-room, NVS key like "ROOM_0042_MODE_0001"
```

### 7.2 Predefined Modes

Every room gets 3 built-in modes:

| Mode ID | Mode Name | Behavior                                                                     |
| ------- | --------- | ---------------------------------------------------------------------------- |
| 0x0001  | Outside   | All lights off except for exceptions; doors locked; thermostats in away mode |
| 0x0002  | Sleep     | Dim lights (10% or off); thermostats in night setpoint; doors locked         |
| 0x0003  | Home      | Lights normal; thermostats in comfort setpoint; doors unlocked during day    |

User can add custom modes (Movie Night, Dinner, etc.).

### 7.3 User Override & Snap-Back

**Scenario:** Room is in "Outside" mode (lights off). User manually turns on the Kitchen Light.

```
t=0min:       Mode "Outside" activated. Kitchen Light UID=0x0042 target state = OFF.
t=2min:       User taps Kitchen Light in UI → sends ON command.
t=2min:       Light turns ON (actual state = ON, target state still OFF).
              Store override: uid=0x0042, actual=ON, mode_target=OFF.
t=5min:       User doesn't interact. Light stays ON.
t=30min:      User manually re-activates "Outside" mode.
              Controller sends all device states from mode definition.
              Kitchen Light UID=0x0042 receives OFF command (snap-back).
              Light goes OFF. Override is cleared.
```

**Data Structure for Overrides:**

```cpp
struct ModeOverride {
  uint16_t device_uid;
  uint8_t device_type;
  uint8_t override_state[6];          // User-set state
  uint8_t mode_target_state[6];       // Mode's default state
  uint32_t override_time_ms;          // When override was set
  uint8_t is_active;                  // Is this override currently in effect?
};

// Per room, storage in NVS: "ROOM_0042_OVERRIDES" (max 256 overrides)
```

### 7.4 Applying a Mode

```cpp
void apply_room_mode(uint16_t room_uid, uint16_t mode_id) {
  RoomMode mode = load_mode(room_uid, mode_id);

  // Clear all overrides for this room
  clear_overrides(room_uid);

  // Send state command to each device in mode
  for (int i = 0; i < mode.device_state_count; i++) {
    uint16_t device_uid = mode.device_states[i].device_uid;
    uint8_t device_type = mode.device_states[i].device_type;
    uint8_t target_state[6] = mode.device_states[i].target_state;

    // Encode command from target_state
    MessagePacket msg = encode_device_command(device_uid, device_type, target_state);

    // Send with fallback chain
    send_with_fallback(msg, device_uid);
  }

  // Save as room's current mode
  save_room_current_mode(room_uid, mode_id);
}
```

### 7.5 Recording a New Mode

User can record a mode by setting devices to desired states, then pressing "Save as Mode".

```cpp
void record_room_mode(uint16_t room_uid, const char* mode_name) {
  RoomMode new_mode;
  new_mode.mode_id = generate_unique_mode_id(room_uid);
  strcpy(new_mode.mode_name, mode_name);

  // Scan all devices in room; read their current state via QUERY_STATE
  vector<uint16_t> devices_in_room = get_devices_by_room(room_uid);
  for (uint16_t uid : devices_in_room) {
    // Send QUERY_STATE
    MessagePacket query = build_query_state_packet(uid);
    send_with_fallback(query, uid);

    // Wait for STATE_RESPONSE
    StateResponse resp = wait_for_state_response(uid, timeout_ms=5000);

    // Store in mode
    new_mode.device_states[new_mode.device_state_count].device_uid = uid;
    new_mode.device_states[new_mode.device_state_count].device_type = resp.device_type;
    memcpy(new_mode.device_states[new_mode.device_state_count].target_state,
           resp.state_data, sizeof(resp.state_data));
    new_mode.device_state_count++;
  }

  // Save mode to NVS
  save_mode(room_uid, new_mode);
}
```

## 8. Standalone Room Controller

### 8.1 Architecture

A **Room Controller** is an ESP32 that manages a subset of devices (one room) without requiring a Main Controller.

**Key Difference:**

- **Main Controller:** Has a registry of all rooms and devices. Coordinates multi-room scenes, scheduling, global modes.
- **Room Controller:** Manages only its room. All devices in the room are directly connected to it. Can work completely offline.

### 8.2 What's Different?

| Feature            | Main Controller                                        | Room Controller                             |
| ------------------ | ------------------------------------------------------ | ------------------------------------------- |
| Device Registry    | Maps all devices globally (uid → room_uid)             | Maps only local devices (uid → device_type) |
| Room Modes         | Can reference modes from multiple rooms                | Manages modes for its own room only         |
| Scenes/Rules       | Can span multiple rooms                                | Limited to room's devices                   |
| Scheduling         | Global scheduling engine                               | Local scheduling (optional)                 |
| Networking         | Always listening for remote devices                    | Listens only to local devices               |
| Fallback Chain     | Tries all transports                                   | Tries all transports                        |
| Status Heartbeat   | Aggregates status from all devices                     | Aggregates status from local devices only   |
| Connection to Main | Registers itself as a device (uid=room_controller_uid) | Optional; can function without              |

### 8.3 Standalone Room Controller Boot Sequence

```
1. Device powers up → sends AnnouncementPacket with device_type=ROOM_CONTROLLER.
2. If Main Controller is detected (via discovery):
   - Room Controller registers itself.
   - Gives Main Controller the list of local devices.
   - Main Controller can now send commands to devices via this Room Controller.
3. If no Main Controller detected:
   - Room Controller operates fully standalone.
   - Local UI (physical buttons, touchscreen) controls devices.
   - No remote access (unless user adds Main Controller later).
4. User adds Main Controller:
   - Main Controller detects Room Controller's announcement.
   - User pairs them in UI.
   - Room Controller now routes commands from Main Controller to local devices.
```

### 8.4 Device List Propagation

When a Room Controller boots, it broadcasts a **DEVICE_LIST_ANNOUNCEMENT**:

```cpp
struct DeviceListAnnouncement {
  uint8_t magic[2];                   // {0xAA, 0x55}
  uint16_t src_uid;                   // Room Controller's UID
  uint8_t packet_type;                // 0x20 (DEVICE_LIST)
  uint8_t device_count;               // N devices in this room

  struct {
    uint16_t device_uid;
    uint8_t device_type;
    uint8_t supported_transports;
  } devices[MAX_DEVICES];             // Up to 32 devices per room
};
```

Main Controller receives this and updates its registry.

### 8.5 Remote Command Forwarding

If Main Controller sends a command to a device that's local to a Room Controller:

```
Main (0x0001) → Kitchen Light (0x0042):
  Message arrives at Room Controller (0x0100).
  Room Controller sees dst_uid=0x0042 is local.
  Forwards to 0x0042 (using same message, same seq_id).
  0x0042 sends ACK to Room Controller.
  Room Controller forwards ACK back to Main.
```

### 8.6 Setup Wizard on Room Controllers

The **setup wizard runs on BOTH main and room controllers** — not just the main controller.

**Room Controller first-boot wizard flow:**

```
1. Power on → No WiFi configured → Start captive portal (see 8.7)
2. User connects to AP, selects WiFi network, enters password
3. Room Controller connects to WiFi
4. Wizard starts: "Name this room?" → user types "Kitchen"
5. Wizard: "Scan for devices?" → discovers nearby unpaired devices
6. For each discovered device:
   - "Is this your [LIGHT]?" → Yes/No
   - If yes: assign UID, name it, register locally
7. Wizard complete → room is operational (standalone or paired to main)
```

**Main Controller first-boot wizard flow:**
Same as above, but additionally:

- After WiFi setup: "Scan for room controllers?" → discovers existing room controllers
- For each room controller: pair it, pull its device list
- User can also register devices directly to rooms from main controller

### 8.7 Captive Portal (Controllers Only)

**Drop provision_portal for regular devices** — auto_pair handles device registration entirely.

**Keep captive portal on controllers (main + room) for WiFi setup only:**

```cpp
struct CaptivePortalConfig {
  char ap_ssid[32];          // "SmartHome-XXXX" (auto-generated from UID)
  char ap_password[16];      // Default: "setup1234" (or open)
  bool show_network_scan;    // true — always scan nearby networks
};
```

**Key change: Network scanner instead of manual SSID entry.**

Controller boots unpaired → creates WiFi AP → user connects → captive portal shows:

```
┌─────────────────────────────────┐
│   Smart Home Setup              │
│                                 │
│   Select your WiFi network:     │
│   ┌───────────────────────────┐ │
│   │ ● MyHomeWiFi      -62dBm │ │
│   │ ○ Neighbor5G       -78dBm│ │
│   │ ○ OfficeNet        -85dBm│ │
│   └───────────────────────────┘ │
│                                 │
│   Password: [____________]      │
│                                 │
│   [Connect]                     │
└─────────────────────────────────┘
```

**Implementation:**

- Use `esp_wifi_scan_start()` / `esp_wifi_scan_get_ap_records()` to list nearby APs
- Show SSID + signal strength, sorted by signal
- User picks from list (no typing SSID), only types password
- After successful connection, redirect to setup wizard

---

## 9. Limits & Memory Calculations

### 9.1 New Limits (ESP32-based)

**Main Controller:**

```cpp
#define MAX_DEVICES                 256   // From 16; 2-byte UID allows up to 65k
#define MAX_ROOMS                   64    // From 8; support larger homes
#define MAX_DEVICES_PER_ROOM        32    // From 4
#define MAX_MODES_PER_ROOM          16    // Device states per room + 3 defaults
#define MAX_DEVICE_OVERRIDES        512   // For mode override tracking
#define MAX_RULES                   128   // From 16; scene rules
#define MAX_TASKS                   64    // From 16; scheduled tasks
#define MAX_PAIRING_CANDIDATES      16    // From 8
#define MAX_TRANSPORT_FALLBACK      5     // Fixed
```

**Room Controller:**

```cpp
#define MAX_LOCAL_DEVICES           64    // Devices managed by this controller
#define MAX_MODES_PER_ROOM          16
#define MAX_DEVICE_OVERRIDES        128
#define MAX_RULES                   32    // Local rules only
#define MAX_TASKS                   32    // Local scheduling
```

### 9.2 Memory Breakdown (Main Controller)

```
Device Registry (256 devices):
  Per device: uid(2) + room_uid(2) + device_type(1) + transport(1) + name(32) = 38 bytes
  Total: 256 × 38 = 9,728 bytes

Room Registry (64 rooms):
  Per room: room_uid(2) + name(32) + mode_id(2) + device_count(1) = 37 bytes
  Total: 64 × 37 = 2,368 bytes

Mode Definitions (64 rooms × 16 modes):
  Per mode: mode_id(2) + name(32) + device_states(32 × 8) = 290 bytes
  Total: 64 × 16 × 290 = 297,280 bytes → use NVS, load on-demand

Device Overrides (512 total):
  Per override: device_uid(2) + override_state(6) + target_state(6) + timestamp(4) + active(1) = 19 bytes
  Total: 512 × 19 = 9,728 bytes

Rules (128):
  Per rule: rule_id(2) + conditions[8] + actions[4] + enabled(1) = ~50 bytes
  Total: 128 × 50 = 6,400 bytes

Tasks (64):
  Per task: task_id(2) + cron_expr(16) + enabled(1) + actions[4] = ~30 bytes
  Total: 64 × 30 = 1,920 bytes

Event Log (256 entries):
  Per entry: source_uid(2) + event_type(1) + timestamp(4) + message(48) = 55 bytes
  Total: 256 × 55 = 14,080 bytes

TOTAL RAM ESTIMATE: ~50 KB (excluding NVS/flash modes)
```

**Fit comfortably on ESP32 (520 KB SRAM available).**

### 9.3 NVS/Flash Storage

```
Device Registry:         ~10 KB (compressible)
Room Registry:           ~2 KB
Modes (all):             ~300 KB (can be large; use external SPI flash if needed)
Rules:                   ~7 KB
Tasks:                   ~2 KB
Pairing Queue:           ~500 bytes
Config/Misc:             ~10 KB

TOTAL: ~330 KB (fits in ESP32's default NVS + SPIFFS, or use external 16MB SPI flash)
```

---

## 10. Scene & Scheduler Changes

### 10.1 Mode Awareness in Scenes

Scenes now respect room modes. A scene can be:

- **Mode-agnostic:** Runs regardless of current mode (e.g., "Light sensor > 1000 lux → turn on AC").
- **Mode-dependent:** Only runs in specific modes (e.g., "In Sleep mode, if motion detected → log event (don't turn on light)").

```cpp
struct SceneRule {
  uint16_t rule_id;
  char rule_name[32];

  // Trigger
  struct {
    uint16_t device_uid;
    uint8_t condition_type;           // TEMP_ABOVE, MOTION_DETECTED, STATE_EQUALS, etc.
    uint8_t condition_param[2];
  } conditions[8];
  uint8_t condition_count;

  // Actions
  struct {
    uint16_t device_uid;
    uint8_t device_type;
    uint8_t function_code;
    uint8_t params[6];
  } actions[4];
  uint8_t action_count;

  // Mode constraints
  uint8_t mode_specific;              // 0 = any mode, 1 = specific modes only
  uint16_t allowed_modes[16];         // List of mode IDs where this rule is active
  uint8_t allowed_mode_count;

  uint8_t enabled;
};
```

### 10.2 Override Mechanism in Scheduler

When a scheduled task runs, it can temporarily override the current room mode.

```cpp
struct ScheduledTask {
  uint16_t task_id;
  char task_name[32];

  // Timing
  uint8_t task_type;                  // INTERVAL, TIME_OF_DAY, ONE_SHOT
  uint32_t cron_expr_or_interval;

  // Actions
  struct {
    uint16_t device_uid;
    uint8_t device_type;
    uint8_t function_code;
    uint8_t params[6];
  } actions[8];
  uint8_t action_count;

  // Override behavior
  uint8_t override_mode;              // 0 = respect current mode, 1 = override temporarily
  uint32_t override_duration_ms;      // Duration of override (0 = until next mode change)

  uint8_t enabled;
};
```

**Example:** User creates a scheduled task: "At 7:00 AM, turn on Bedroom Light at 50%."

- If room is in "Sleep" mode and task runs, light turns ON (temporary override).
- When user manually applies "Wake" mode, override is cleared (mode snap-back).
- Or after `override_duration_ms`, override expires.

### 10.3 Snap-Back Logic

```cpp
void apply_room_mode_with_snap_back(uint16_t room_uid, uint16_t mode_id) {
  // Cancel all active overrides
  vector<ModeOverride> active_overrides = get_active_overrides(room_uid);
  for (ModeOverride ovr : active_overrides) {
    ovr.is_active = 0;
    save_override(ovr);
  }

  // Send mode device states to all devices (restoring defaults)
  RoomMode mode = load_mode(room_uid, mode_id);
  for (int i = 0; i < mode.device_state_count; i++) {
    uint16_t device_uid = mode.device_states[i].device_uid;
    MessagePacket msg = encode_device_command(device_uid,
                                              mode.device_states[i].device_type,
                                              mode.device_states[i].target_state);
    send_with_fallback(msg, device_uid);
  }

  save_room_current_mode(room_uid, mode_id);
}
```

---

## 11. Velocity-Sensitive Encoder Control

### 11.1 The Problem

Current encoder: fixed `adj_delta * 5` brightness increment per step. Slow rotation and fast rotation produce the same per-step change. This feels unresponsive — you want it to behave like the macOS/Windows volume slider: slow turn = fine adjustment, fast turn = jump quickly.

### 11.2 Velocity Detection in ISR

Add timestamp tracking to the encoder ISR. On each valid quadrature transition, record `esp_timer_get_time()`:

```cpp
// Added to RotaryEncoder class
volatile int64_t _last_step_time_us;    // Timestamp of last valid step
volatile int64_t _step_interval_us;     // Time between last two steps

// In ISR (on valid CW or CCW transition):
int64_t now = esp_timer_get_time();
_step_interval_us = now - _last_step_time_us;
_last_step_time_us = now;
```

### 11.3 Velocity → Multiplier Mapping

Application reads velocity and computes a dynamic increment:

```cpp
// New method on RotaryEncoder
float getVelocityMultiplier() {
    int64_t interval = _step_interval_us;
    int64_t age = esp_timer_get_time() - _last_step_time_us;

    // If encoder hasn't moved in 300ms, consider it stopped
    if (age > 300000) return 1.0f;

    // Map interval to multiplier (shorter interval = faster = bigger jumps)
    if (interval < 5000)   return 10.0f;  // < 5ms  between steps → blazing fast
    if (interval < 15000)  return 6.0f;   // < 15ms → fast
    if (interval < 40000)  return 3.0f;   // < 40ms → medium
    if (interval < 80000)  return 1.5f;   // < 80ms → moderate
    return 1.0f;                           // > 80ms → fine/slow
}
```

### 11.4 Application-Level Usage

Replace the fixed `* 5` with velocity-aware increment:

```cpp
// BEFORE (current):
int new_level = cached_light_level + adj_delta * 5;

// AFTER:
float mult = enc_adj.getVelocityMultiplier();
int step = (int)(5.0f * mult);  // Base step=5, scaled by velocity
int new_level = cached_light_level + adj_delta * step;
new_level = std::clamp(new_level, 0, 255);
```

**Behavior:**

| Rotation Speed | Interval | Multiplier | Step Size | 0→100% in  |
| -------------- | -------- | ---------- | --------- | ---------- |
| Slow careful   | >80ms    | 1.0x       | 5         | ~50 clicks |
| Normal         | 40-80ms  | 1.5x       | 7         | ~35 clicks |
| Quick          | 15-40ms  | 3.0x       | 15        | ~17 clicks |
| Fast spin      | 5-15ms   | 6.0x       | 30        | ~9 clicks  |
| Flick          | <5ms     | 10.0x      | 50        | ~5 clicks  |

### 11.5 Smooth Transitions

When encoder velocity produces large jumps, use the PWMDimmer's existing fade capability so the light doesn't visually "snap":

```cpp
// Instead of immediate set:
if (step > 10) {
    pwm.fadeTo(new_level, 100);  // 100ms fade for big jumps
} else {
    pwm.setLevel(new_level);     // Instant for fine adjustments
}
```

### 11.6 Works for All Device Types

This velocity logic isn't just for brightness. Same pattern applies to:

| Context             | Slow Turn        | Fast Turn         |
| ------------------- | ---------------- | ----------------- |
| Light brightness    | ±2% per click    | ±20% per click    |
| Color temperature   | ±100K per click  | ±1000K per click  |
| Thermostat setpoint | ±0.5°C per click | ±3°C per click    |
| Blinds position     | ±5% per click    | ±25% per click    |
| Speaker volume      | ±2% per click    | ±15% per click    |
| Menu scrolling      | 1 item per click | 5 items per click |

### 11.7 Files Changed

| File                                      | Changes                                                                                              |
| ----------------------------------------- | ---------------------------------------------------------------------------------------------------- |
| `components/hardware/encoder/encoder.h`   | Add `_last_step_time_us`, `_step_interval_us` volatile fields. Add `getVelocityMultiplier()` method. |
| `components/hardware/encoder/encoder.cpp` | Record timestamps in ISR on valid transitions. Implement velocity calculation.                       |
| `devices/controller/main/main.cpp`        | Replace fixed `* 5` with velocity-aware increment in `handleEncoders()`. Add fade for big jumps.     |

---

## 12. Voice Assistant Integration (Alexa, Siri, Google Home)

### 11.1 The Problem

Users want to say "Alexa, turn on the kitchen light" or "Hey Siri, set bedroom to sleep mode" and have it work with our ecosystem. We don't build our own voice recognition — we bridge into existing platforms.

### 11.2 How It Works

The **main controller** (or a room controller if standalone) runs a bridge service that translates between voice assistant protocols and our internal UID-based messaging.

```
User → "Alexa, turn on kitchen light"
  → Alexa Cloud → Our MQTT broker → Main Controller
    → Main Controller translates to: dst_uid=0x0042, func=LIGHT_ON
    → Sends to Room Controller → Device turns on → ACK back
    → Main Controller → MQTT → Alexa Cloud → "OK"
```

### 11.3 Supported Platforms & Protocols

| Platform           | Protocol                                   | How It Connects                                                                                                    |
| ------------------ | ------------------------------------------ | ------------------------------------------------------------------------------------------------------------------ |
| **Amazon Alexa**   | MQTT + Alexa Smart Home Skill API          | ESP32 connects to AWS IoT Core via MQTT. Alexa skill maps voice commands to MQTT topics.                           |
| **Google Home**    | MQTT + Google Smart Home Actions           | Same MQTT broker, Google Actions fulfillment translates intents.                                                   |
| **Apple HomeKit**  | HAP (HomeKit Accessory Protocol) over WiFi | ESP32 runs HAP server directly (no cloud needed). Library: `esp-homekit-sdk`. Local-only — works without internet. |
| **Home Assistant** | MQTT or REST API                           | Most flexible. MQTT auto-discovery or ESPHome-style integration.                                                   |

### 11.4 Architecture: MQTT Bridge on Controller

The main controller runs an MQTT client that maps our internal device registry to MQTT topics:

```cpp
// MQTT topic structure
// smarthome/{home_uid}/room/{room_uid}/device/{device_uid}/cmd    ← commands IN
// smarthome/{home_uid}/room/{room_uid}/device/{device_uid}/state  ← status OUT

struct MQTTBridge {
  esp_mqtt_client_handle_t mqtt_client;
  char broker_url[128];          // User-configurable (local Mosquitto or cloud)
  uint16_t home_uid;             // Unique home identifier
  bool connected;

  // Maps incoming MQTT topic → internal UID message
  void onMqttMessage(const char* topic, const char* payload);

  // Publishes device state changes to MQTT
  void publishState(uint16_t device_uid, uint8_t device_type, const uint8_t* status, uint8_t len);

  // Auto-discovery: publishes device list so Home Assistant / Alexa auto-detects devices
  void publishDiscovery();
};
```

### 11.5 MQTT Topic Mapping

**Commands (voice assistant → our system):**

```
Topic:   smarthome/0x0001/room/0x0100/device/0x0042/cmd
Payload: {"function": "SET_BRIGHTNESS", "param": 65}
```

Controller receives this → translates to internal MessagePacket:

```
dst_uid=0x0042, device_type=LIGHT, function_code=SET_BRIGHTNESS, params=[65]
```

**State updates (our system → voice assistant):**

```
Topic:   smarthome/0x0001/room/0x0100/device/0x0042/state
Payload: {"on": true, "brightness": 65}
```

Published whenever a device's status heartbeat reports a change.

**Room modes (voice → mood):**

```
Topic:   smarthome/0x0001/room/0x0100/mode/cmd
Payload: {"mode": "SLEEP"}
```

### 11.6 Home Assistant Auto-Discovery

For Home Assistant, publish MQTT discovery messages on connect so devices auto-appear:

```
Topic:   homeassistant/light/0x0042/config
Payload: {
  "name": "Kitchen Light",
  "unique_id": "smarthome_0042",
  "command_topic": "smarthome/0x0001/room/0x0100/device/0x0042/cmd",
  "state_topic": "smarthome/0x0001/room/0x0100/device/0x0042/state",
  "brightness": true,
  "color_temp": true
}
```

Home Assistant sees this and creates the entity automatically. Same concept for Alexa (via Alexa MQTT Bridge skill) and Google Home.

### 11.7 Apple HomeKit (Local, No Cloud)

HomeKit is special — runs locally on the controller without any cloud:

```cpp
struct HomeKitBridge {
  // Uses esp-homekit-sdk or esp-hap
  // Each device in registry → HAP accessory
  // Device types map to HomeKit service types:
  //   LIGHT       → HAP_SERV_LIGHTBULB
  //   SENSOR      → HAP_SERV_TEMPERATURE_SENSOR
  //   SWITCH      → HAP_SERV_SWITCH
  //   SOCKET      → HAP_SERV_OUTLET
  //   LOCK        → HAP_SERV_LOCK_MECHANISM
  //   GARAGE_DOOR → HAP_SERV_GARAGE_DOOR_OPENER
  //   FAN         → HAP_SERV_FAN_V2
  //   THERMOSTAT  → HAP_SERV_THERMOSTAT
  //   BLINDS      → HAP_SERV_WINDOW_COVERING

  char setup_code[11];  // "111-22-333" format, shown during pairing
  bool paired;
};
```

User opens Apple Home app → "Add Accessory" → scans QR code or enters setup code → all devices appear in Apple Home organized by room. Siri commands work immediately.

### 11.8 What Runs Where

| Component                | Main Controller         | Room Controller (standalone) |
| ------------------------ | ----------------------- | ---------------------------- |
| MQTT Bridge              | Yes (all devices)       | Yes (local devices only)     |
| HomeKit Bridge           | Yes                     | Yes                          |
| Alexa/Google integration | Via MQTT cloud          | Via MQTT cloud               |
| Home Assistant           | Via MQTT auto-discovery | Via MQTT auto-discovery      |

### 11.9 User Setup Flow

During setup wizard (on controller):

```
1. "Enable voice assistants?" → Yes/No
2. If yes: "Which platforms?"
   ☑ Amazon Alexa
   ☑ Google Home
   ☑ Apple HomeKit
   ☑ Home Assistant
3. For MQTT-based (Alexa, Google, HA):
   - "MQTT broker address?" → local IP or cloud URL
   - Auto-detect if Mosquitto is running on local network
4. For HomeKit:
   - Show QR code + setup code on controller screen
   - "Open Apple Home app and scan this code"
5. Done — devices auto-appear in all selected platforms
```

---

## 13. Files Changed

All C++ headers and source files that must be modified or created:

### Core Protocol

| File                              | Changes                                                                                                                                   |
| --------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------- |
| `include/protocol/message.h`      | New MessagePacket struct (16 bytes); AnnouncementPacket, AckPacket, HeartbeatPacket. Remove old MsgType enums. Add new packet_type codes. |
| `include/protocol/device_types.h` | New DeviceType enum (0x01–0x0D). New function code enums per device type.                                                                 |
| `include/protocol/uid_system.h`   | UID resolution functions, UID lookup tables.                                                                                              |

### Device Registry & Storage

| File                                 | Changes                                                                                                 |
| ------------------------------------ | ------------------------------------------------------------------------------------------------------- |
| `include/registry/device_registry.h` | Replace MAC-based registry with UID-based. New struct MainControllerDeviceMap.                          |
| `include/registry/room_registry.h`   | Expand MAX_DEVICES_PER_ROOM, MAX_ROOMS. Replace MAC arrays with UID arrays.                             |
| `include/registry/nvs_storage.h`     | NVS key naming: DEVICE_UID, ROOM_UID, DEVICE_NAME, DEFAULT_TRANSPORT. Helper functions for UID storage. |

### Transport Layer

| File                                    | Changes                                                                                 |
| --------------------------------------- | --------------------------------------------------------------------------------------- |
| `include/transport/transport_layer.h`   | Add fallback chain logic. New struct DeviceTransportInfo. remove single-transport code. |
| `include/transport/esp_now_transport.h` | Adapt to new packet format; ensure ACK matching by seq_id.                              |
| `include/transport/ble_transport.h`     | Adapt to new packet format.                                                             |
| `include/transport/wifi_transport.h`    | Adapt to new packet format.                                                             |
| `include/transport/lora_transport.h`    | Adapt to new packet format.                                                             |
| `include/transport/zigbee_transport.h`  | Adapt to new packet format.                                                             |

### Auto-Discovery, Pairing & Setup

| File                                                    | Changes                                                                                                                                                                    |
| ------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `include/pairing/discovery.h`                           | Rewrite for Apple-like flow. New PairingCandidate struct. Remove old 5-state pairing.                                                                                      |
| `include/pairing/pairing_flow.h`                        | New PAIR_DEVICE command packet. UID assignment logic.                                                                                                                      |
| `components/system/setup_wizard/setup_wizard.h`         | Run on BOTH main + room controllers. Add WiFi network scan step. Add room naming for room controllers.                                                                     |
| `components/system/provision_portal/provision_portal.h` | **Remove for devices** (auto_pair replaces it). **Keep as captive portal on controllers only** for WiFi setup with network scanner (esp_wifi_scan). No manual SSID typing. |

### Heartbeat & Status

| File                                 | Changes                                                                                    |
| ------------------------------------ | ------------------------------------------------------------------------------------------ |
| `include/heartbeat/heartbeat.h`      | New 2-minute heartbeat. StatusHeartbeat struct. Duplicate suppression logic. Wake-up poll. |
| `include/heartbeat/status_tracker.h` | HeartbeatTracker struct with CRC-based duplicate detection.                                |

### Room Modes/Moods

| File                             | Changes                                                                               |
| -------------------------------- | ------------------------------------------------------------------------------------- |
| `include/modes/room_modes.h`     | New RoomMode struct. Predefined modes (Outside, Sleep, Home). Mode application logic. |
| `include/modes/mode_overrides.h` | New ModeOverride struct. Override tracking and snap-back.                             |

### Scenes & Scheduler

| File                            | Changes                                                                         |
| ------------------------------- | ------------------------------------------------------------------------------- |
| `include/scenes/scene_engine.h` | Add mode_specific field. Allowed_modes list. Condition/action encoding updates. |
| `include/scheduler/scheduler.h` | Add override_mode and override_duration_ms fields. Snap-back logic.             |

### Room Controller

| File                                                 | Changes                                                                                                           |
| ---------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------- |
| `include/room_controller/room_controller.h`          | New RoomControllerMode enum (STANDALONE vs. PAIRED_TO_MAIN). Device list broadcasting. Remote command forwarding. |
| `include/room_controller/device_list_announcement.h` | DeviceListAnnouncement struct and broadcast logic.                                                                |

### Main Refactoring

| File               | Changes                                                                    |
| ------------------ | -------------------------------------------------------------------------- |
| `src/main.cpp`     | Update initialization to use new UID system, new heartbeat, new discovery. |
| `src/config.h`     | Update MAX_* limits as per section 9.                                      |
| `include/compat.h` | Deprecation layer for MAC-based code (if any legacy code remains).         |

### Testing & Logging

| File                                  | Changes                                      |
| ------------------------------------- | -------------------------------------------- |
| `include/logging/event_logger.h`      | Update EventEntry to use UID instead of MAC. |
| `include/notify/notification_queue.h` | Update to use UID.                           |

### Voice Assistant Integration

| File                              | Changes                                                                                            |
| --------------------------------- | -------------------------------------------------------------------------------------------------- |
| `include/bridge/mqtt_bridge.h`    | **NEW.** MQTT client, topic mapping, auto-discovery publishing, command→UID translation.           |
| `include/bridge/homekit_bridge.h` | **NEW.** HAP server, device_type→HAP service mapping, setup code display. Uses `esp-homekit-sdk`.  |
| `include/bridge/voice_config.h`   | **NEW.** User config: which platforms enabled, MQTT broker URL, HomeKit setup code. Stored in NVS. |

---

## 14. Implementation Phases

### Phase 1: Foundation (Weeks 1–2)

- [ ] Implement new packet format (MessagePacket, AckPacket, AnnouncementPacket).
- [ ] Create UID system and resolution tables.
- [ ] Adapt transport layer to new packet format.
- [ ] Update all 5 transport implementations (ESP-NOW, BLE, WiFi, LoRa, Zigbee).

### Phase 2: Discovery & Pairing (Week 3)

- [ ] Implement Apple-like auto-discovery flow.
- [ ] New PAIR_DEVICE command and UID assignment.
- [ ] Room selection in pairing UI.
- [ ] Update device registry to store UID mappings.

### Phase 3: Heartbeat & Transport Fallback (Week 4)

- [ ] Implement 2-minute status heartbeat.
- [ ] Duplicate suppression logic (CRC-based).
- [ ] Wake-up poll ("are you awake?").
- [ ] Transport fallback chain with 3-second timeouts.
- [ ] Default transport learning.

### Phase 4: Room Modes (Week 5)

- [ ] Implement RoomMode struct and storage.
- [ ] Predefined modes (Outside, Sleep, Home).
- [ ] Mode application and device state synchronization.
- [ ] Override tracking and snap-back.

### Phase 5: Standalone Room Controller (Week 6)

- [ ] Device list announcement and propagation.
- [ ] Remote command forwarding logic.
- [ ] Standalone vs. paired-to-main modes.
- [ ] Local UI updates for room-only control.

### Phase 6: Scenes, Scheduler, Rules (Week 7)

- [ ] Mode awareness in scene rules.
- [ ] Override mechanism in scheduler.
- [ ] Snap-back for scheduled tasks.
- [ ] Testing of cross-component interactions.

### Phase 7: Testing & Polish (Week 8)

- [ ] Integration testing across all components.
- [ ] Memory profiling and optimization.
- [ ] UI refinement for new paradigm.
- [ ] Documentation and API documentation.

---

## 15. Migration Strategy (For Existing Systems)

### 13.1 Backward Compatibility Layer

If you have existing devices with MAC-based registries:

1. **Create a migration script** that:
    - Reads old device MAC from NVS.
    - Generates a new 2-byte UID (e.g., hash last 2 bytes of MAC).
    - Stores UID in device's NVS.
    - Updates main controller's registry: old_mac → new_uid.

2. **Keep a legacy translation table** in main controller:
    - `old_mac → uid` mapping.
    - Deprecated after 1 month.

3. **No network changes required:**
    - New packet format is incompatible with old format anyway.
    - Force a "factory reset + re-pairing" for all devices on major version bump.

### 13.2 Deprecation Timeline

```
v1.x (current):  MAC-based, 32-byte packets
v2.0 (new):      UID-based, 16-byte packets, legacy migration script included
v2.5+:           Legacy layer removed; UID-only
```

---

## 16. Security Considerations

### 14.1 UID Space

With 2-byte UIDs (0x0001–0xFFFF = 65,535 valid UIDs):

- Sufficient for large smart homes (256–512 devices).
- If you need more: can extend to 4-byte UIDs (backward-incompatible).

### 14.2 Command Validation

- Controller MUST validate that a device type matches its declared type in registry.
- Device MUST validate that sender has authority (e.g., main controller UID matches stored UID).

### 14.3 Encryption (Out of Scope for This Design Doc)

- Recommend: Add optional AES-128-CBC to MessagePacket payload.
- Use TLS for WiFi/cloud communication.
- BLE: Use BLE encryption layer.

---

## 17. Open Questions & Future Work

1. **What happens if a device is discovered but user takes >1 hour to name it?**
    - Current design: Pairing candidate expires after 30 minutes; device must re-announce.
    - Alternative: Extend timeout, or allow editing pairing queue.

2. **Multi-home support (cottage + main house)?**
    - Current design: One main controller per ecosystem.
    - Future: Add "home_id" (2 bytes) to UID system for multi-home. Out of scope now.

3. **Batch commands (send same command to multiple devices)?**
    - Current design: Send individual messages with fallback chain.
    - Future: Add batch message type that lists [dst_uid_1, dst_uid_2, ...].

4. **Voice commands & NLP?**
    - Covered in section 11 (Voice Assistant Integration). Alexa, Siri, Google Home, Home Assistant all supported via MQTT bridge + HomeKit.

5. **Zigbee hub vs. direct Zigbee on ESP32?**
    - Current design: Zigbee as one transport option.
    - Unclear if ESP32 has native Zigbee stack; may need external coordinator module.

---

## 18. References & Example Implementations

### 16.1 Example: Full Pairing Flow

```cpp
// User presses "Add Device" in UI

// 1. Device powers up, sends AnnouncementPacket with uid=0x0000
AnnouncementPacket announce = {
  magic: {0xAA, 0x55},
  uid: 0x0000,
  device_type: 0x01,  // LIGHT
  supported_transports: 0x03,  // ESP-NOW (bit0) + BLE (bit1)
  fw_version: 0x0102,
  state_flags: PAIRING,
};
device.send_broadcast(announce);

// 2. Main controller receives, shows user "New LIGHT device found"
// User says: "Yes, it's in the Kitchen"

// 3. UI shows: "Assign UID: [0x0042] ← (or auto) | Name: [Kitchen Light]"
// User leaves defaults

// 4. Main controller sends PAIR_DEVICE
MessagePacket pair_cmd = {
  magic: {0xAA, 0x55},
  src_uid: 0x0001,  // Main controller
  dst_uid: 0x0000,  // Broadcast to unassigned
  device_type: 0x01,  // LIGHT
  function_code: 0xFE,  // PAIR
  seq_id: 1,
  param_len: 4,
  params: {
    0x42, 0x00,  // new_uid = 0x0042 (little-endian)
    0xFF, 0xFF,  // room_uid = 0xFFFF (main controller's room, or standalone)
  },
};
main_controller.send_with_fallback(pair_cmd, 0x0000);

// 5. Device receives PAIR_DEVICE, validates device_type=0x01 match
// Stores in NVS: DEVICE_UID=0x0042, DEVICE_NAME="Kitchen Light"
// Sends ACK
AckPacket ack = {
  magic: {0xAA, 0x55},
  src_uid: 0x0000,  // Soon to be 0x0042
  dst_uid: 0x0001,
  seq_id: 1,
};
device.send_with_fallback(ack, 0x0001);

// 6. Main controller receives ACK, stores mapping
MainControllerDeviceMap entry = {
  device_uid: 0x0042,
  room_uid: 0xFFFF,
  device_type: 0x01,
  device_name: "Kitchen Light",
  default_transport: ESP_NOW,  // Last used transport
};
main_controller.registry.add(entry);

// 7. Device now sends STATUS_HEARTBEAT every 2 minutes
// Life is good!
```

---

## 19. Checklist for User Review

Before code implementation, verify:

- [ ] **Packet Sizes:** Are 16-byte (message), 7-byte (ACK), 22-byte (announcement) acceptable?
- [ ] **UID Range:** Is 2-byte UID sufficient, or should we support 4-byte?
- [ ] **Device Type Codes:** Are the 13 device types comprehensive? Any missing?
- [ ] **Function Codes:** Are the proposed function codes for each device type correct/complete?
- [ ] **Heartbeat Interval:** Is 2 minutes the right balance? (shorter = more power; longer = slower responsiveness)
- [ ] **Duplicate Suppression:** Should we use 5 identical statuses (10 min), or a different threshold?
- [ ] **Transport Fallback Timeouts:** Is 3 seconds per transport appropriate? (shorter = faster failure; longer = slower fallback)
- [ ] **Limits:** Are MAX_DEVICES=256, MAX_ROOMS=64 reasonable?
- [ ] **Mode Snap-Back:** Does the override & snap-back behavior match your expectations?
- [ ] **Standalone Room Controller:** Should it support local scheduling, or only manual control + pairing to main?
- [ ] **Migration Path:** Acceptable to force re-pairing all devices on v2.0 upgrade?

---

**End of Design Document**

---

**Next Steps:**

1. User reviews and approves (or suggests edits).
2. Clarify any ambiguities (e.g., exact CRC algorithm for heartbeat dedup).
3. Create detailed API documentation for each module.
4. Begin Phase 1 implementation.
