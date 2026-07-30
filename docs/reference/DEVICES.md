# Device reference

Seven firmwares. Each is a self-contained ESP-IDF project in `devices/` that
pulls shared code from `components/` via `EXTRA_COMPONENT_DIRS`.

| Device            | Chip              | `DeviceType`      | Lines | Build target |
| ----------------- | ----------------- | ----------------- | ----- | ------------ |
| `controller`      | ESP32-S3 WROOM    | `MAIN_CONTROLLER` | 2022  | `esp32s3`    |
| `room-controller` | ESP32-S3 WROOM    | `ROOM_CONTROLLER` | 881   | `esp32s3`    |
| `intercom`        | XIAO ESP32-S3     | `DOORBELL`        | 470   | `esp32s3`    |
| `garage-door`     | ESP32             | `GARAGE_DOOR`     | 467   | `esp32`      |
| `smart-light`     | XIAO ESP32-C6     | `LIGHT`           | 312   | `esp32c6`    |
| `sensor-node`     | ESP32             | `SENSOR`          | 294   | `esp32`      |
| `smart-socket`    | any ESP32 variant | `OUTLET`          | 235   | `esp32`      |

```bash
cd devices/smart-light
idf.py set-target esp32c6
idf.py build flash monitor
```

---

## What every device shares

`DeviceRuntime` is the half of every firmware that is identical, and it is the
reason a device firmware is 250 lines rather than 900. It owns:

- NVS, `DeviceIdentity`, `Protocol` and ESP-NOW startup, in that order
- the universal function codes — `PING`, `IDENTIFY`, `REBOOT`,
  `FACTORY_RESET`, `QUERY_STATE`, `SET_NAME`, `PAIR_DEVICE`, the heartbeat
  suppression pair
- announcing while unpaired, heartbeating once paired

A device supplies three things and gets all of that:

```cpp
DeviceRuntimeConfig cfg;
cfg.type       = DeviceType::LIGHT;
cfg.on_command = onLightCommand;   // codes specific to this type
cfg.status     = lightStatus;      // its STATE_RESPONSE payload
DeviceRuntime::instance().begin(cfg);
```

`on_command` never sees a universal code, and never sees a code addressed to a
different device type — the runtime rejects those with `WRONG_TYPE` before they
arrive. So a handler only ever deals with its own vocabulary.

Two optional hooks matter more than they look:

- `on_identify` — blink or beep so an installer can tell which unit is which.
- `on_shutdown` — runs before a deliberate reboot. The garage door and the
  doorbell both use it to drop their actuator, so a reboot cannot leave a door
  moving or a strike energised.

---

## controller — the main hub

ESP32-S3 with five displays: an ILI9341 touchscreen running LVGL, an e-paper
status card, and three SSD1306 room OLEDs behind a PCA9548A I²C mux. Two rotary
encoders, eight buttons, four touch pads, a buzzer.

It is the only device that holds the whole picture: `DeviceDirectory`,
`RoomDirectory`, `ModeEngine`, `AutomationEngine` and `PairingManager` all live
here. It claims the reserved UID `0x0001` itself rather than being paired by
anyone — it is the thing that pairs others.

Also runs:

- a WiFi AP and REST dashboard (`web_api.cpp`) on port 80
- the MQTT bridge to Home Assistant — see
  [`../integrations/HOME-ASSISTANT.md`](../integrations/HOME-ASSISTANT.md)

**Preset buttons apply room modes**, they do not trigger scenes by index. S1–S3
are Home / Sleep / Outside; S4 is snap-back, which returns every room to its
active mode and clears manual overrides.

**ALL OFF skips locks and garage doors.** It walks the directory rather than
broadcasting, because a wall button that can unlatch the front door is a defect.

---

## room-controller — one room, standalone

The important property: it works with no main controller present. It holds its
own room's directory, modes and automation, so a house can be built from room
controllers alone and a main controller added later without re-pairing.

When a main controller _is_ present it relays for it — and relaying is closed
by construction. It will only relay for its own main, only to devices in its
own room, and it matches ACKs on sequence **and** source, so a reply from the
wrong device cannot satisfy a pending relay.

---

## intercom — the doorbell

Newest and least proven. Camera, button, microphone, speaker, and a relay for
the door strike.

**What is tested:** the button logic (`components/system/doorbell`) and motion
detection (`components/system/motion_detector`) are ESP-IDF-free and have 24
host tests. That is deliberate — they hold all the rules worth arguing about.

**What is not:** the camera, the MJPEG streamer, the I2S audio and the firmware
wiring have never been compiled or heard.

Behaviour:

| State     | What is happening                                                       |
| --------- | ----------------------------------------------------------------------- |
| Idle      | Camera in grayscale, motion check ~5×/s                                 |
| Ringing   | `REPORT_RING` sent, camera switches to JPEG, stream up, microphone live |
| Answered  | Controller sent `ANSWER`; talk path open                                |
| Timed out | Nobody answered within 60 s; back to idle                               |

Audio is **half duplex**. Full duplex needs acoustic echo cancellation, because
in a doorbell-sized enclosure the microphone hears the speaker and feeds it
straight back. Half duplex has nothing to cancel.

Three safety rules, because this device can open a door:

- `RELEASE_DOOR` is refused unless the sender is a controller.
- The release duration is clamped to 10 s whatever is requested. A strike is a
  coil; held on it overheats.
- The strike is dropped on shutdown, so a reboot mid-release cannot leave the
  coil energised across the reset.

The video stream has **no default token**. An unconfigured unit refuses to
stream rather than serving the front door to whoever finds the port.

---

## garage-door

Relay control with position sensing. Reports `[position 0-100][is_moving]`.

Like the doorbell, it drops its relay on shutdown — a reboot must not leave a
door travelling.

---

## smart-light

ESP32-C6. PWM dimming and addressable RGB.

**Brightness is a percentage everywhere.** v2 puts 0–100 on the wire, the
driver takes 0–100, and Home Assistant is told `brightness_scale: 100`. The
0–255 scale and its conversions are gone; mixing the two was a real bug.

---

## sensor-node

Temperature, humidity, motion and light. Reports climate as two float32s.

v1 sent humidity as a big-endian `uint16 × 100` while receivers decoded a
little-endian float. v2's `protoPutF32` / `protoGetF32` make that class of bug
impossible — there is exactly one way to put a float on the wire.

---

## smart-socket

The simplest firmware in the tree, and worth reading first for that reason. A
relay, a button, and roughly 40 lines that are not boilerplate.

---

## Adding a device

1. `devices/<name>/` with `CMakeLists.txt`, `main/CMakeLists.txt`,
   `main/main.cpp`. Copy `smart-socket`; it is the smallest complete example.
2. If it is a new kind of thing, add a `DeviceType` and an `Fn<Type>` enum in
   `protocol_types.h`. **Never renumber an existing value** — they are on the
   wire. Follow the checklist in
   [`../protocol/PROTOCOL-V2.md`](../protocol/PROTOCOL-V2.md).
3. Fill in `DeviceRuntimeConfig` and write `on_command` and `status`.
4. Add it to the `firmware-build` matrix in `.github/workflows/ci.yml`. A
   device that nothing builds will rot — that is exactly how the intercom
   examples ended up referencing four components that no longer existed.
5. If it actuates something physical, give it an `on_shutdown` that makes the
   actuator safe.
