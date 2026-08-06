# Component reference

Every component in `components/`, what it does, and — the part usually left
unsaid — whether it has ever actually been run.

**Tested** means a suite in `tests/host` exercises it on an ordinary machine
with no ESP32 involved. `built` means CI compiles it but nothing asserts
anything about its behaviour. `never` means exactly that: it has not been
compiled, on any machine, ever.

That distinction is the most useful thing on this page, so it goes first.

A component is a self-contained ESP-IDF component — its own `CMakeLists.txt`,
its own header, no reaching into anyone else's internals. Devices pull them in
through `EXTRA_COMPONENT_DIRS`.

## System

Protocol, registries, and the logic that makes the house a system rather than a pile of devices.

| Status     | Component         | Lines | What it does                                                                                                                                                                          |
| ---------- | ----------------- | ----- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **tested** | `automation`      | 880   | Rules and scheduled tasks, both mode-aware. Safety rules default to running in every mode.                                                                                            |
| **tested** | `config_store`    | 603   | Typed key/value settings in NVS, with bounds-checked getters.                                                                                                                         |
| built      | `debug_dashboard` | 1408  | **Development only, no authentication.** Web UI to read and write variables and call functions live. Never ship it enabled.                                                           |
| **tested** | `device_runtime`  | 528   | The half of every device firmware that is identical: identity, protocol wiring, universal commands, heartbeat.                                                                        |
| **tested** | `doorbell`        | 165   | Doorbell button logic: debounce, ring cooldown, press counting, sessions. No ESP-IDF, so it is testable.                                                                              |
| **tested** | `event_logger`    | 481   | Ring buffer of categorised events for the controller's UI and support.                                                                                                                |
| **tested** | `heartbeat`       | 545   | Liveness. Devices suppress their own beats when nothing changes; the controller notices when they stop.                                                                               |
| **tested** | `modes`           | 1017  | Room modes (Home, Sleep, Outside), manual-override tracking and snap-back.                                                                                                            |
| **tested** | `motion_detector` | 199   | Frame-difference motion detection over a grayscale buffer, with warm-up and cooldown. Also ESP-IDF-free.                                                                              |
| **tested** | `notify`          | 390   | On-screen notification queue for the LVGL panels.                                                                                                                                     |
| **tested** | `pairing`         | 1340  | Both sides of joining a network. `PairingAgent` announces, `PairingManager` accepts and assigns a UID. Includes the install-code proof that gates which announcements reach the user. |
| **tested** | `protocol`        | 2855  | The v2 wire format, transport fallback chain, encryption and device identity. Everything else on the network is built on this.                                                        |
| **tested** | `registry`        | 1407  | UID-keyed device and room directories. Persists pairing data; never persists observed state.                                                                                          |
| **tested** | `room_controller` | 578   | Lets a room controller act for its room and relay for the main controller, with or without one present.                                                                               |
| built      | `setup_wizard`    | 849   | First-boot LVGL flow: network, discovered devices, naming, rooms.                                                                                                                     |
| **tested** | `sleep_manager`   | 319   | Light and deep sleep scheduling for battery devices.                                                                                                                                  |

## Hardware

Peripheral drivers. Each owns one part and knows nothing about the protocol, which is why they are reusable and why none of them are host-tested — they are all register writes.

| Status | Component        | Lines | What it does                                                                                |
| ------ | ---------------- | ----- | ------------------------------------------------------------------------------------------- |
| built  | `addressable`    | 1862  | SK6812 / WS2812B strips over RMT.                                                           |
| built  | `button`         | 711   | Debounced GPIO button with press, release and long-press.                                   |
| built  | `buzzer`         | 1049  | Passive piezo: tones, melodies, and the click/success/error vocabulary the UI uses.         |
| never  | `camera`         | 299   | OV2640 wrapper over Espressif's esp32-camera, with an RAII frame holder. Never compiled.    |
| built  | `displays`       | 0     | GC9A01, ILI9341, ST7789, SSD1306, SSD1357 and e-paper drivers.                              |
| built  | `encoder`        | 1681  | Quadrature rotary encoder with velocity scaling, so a fast turn travels further per detent. |
| never  | `intercom_audio` | 333   | Half-duplex I2S: INMP441 microphone in, MAX98357A amplifier out. Never compiled.            |
| built  | `max98357`       | 536   | I2S class-D amplifier: tones, beeps, PCM playback.                                          |
| built  | `mosfet_driver`  | 827   | Low-side MOSFET switching for LED loads.                                                    |
| built  | `pwm_dimmer`     | 624   | LEDC-based dimming, brightness as a percentage.                                             |
| built  | `relay`          | 630   | Single relay with explicit active-high/low polarity and a safe default state.               |
| built  | `touch`          | 468   | TTP223 capacitive touch pads.                                                               |
| built  | `vibration`      | 895   | Haptic motor pulses.                                                                        |
| built  | `xpt2046`        | 581   | Resistive touch controller for the ILI9341 panel.                                           |

## Wireless

Radios, transports, and what is layered on top of them.

| Status | Component        | Lines | What it does                                                                                 |
| ------ | ---------------- | ----- | -------------------------------------------------------------------------------------------- |
| built  | `ble`            | 2296  | BLE transport, second in the fallback chain.                                                 |
| built  | `esp_mesh`       | 1885  | ESP-MESH, registered with the protocol as another transport.                                 |
| built  | `esp_now`        | 1175  | ESP-NOW transport: the primary radio for device traffic.                                     |
| built  | `lora`           | 1161  | SX1262 long-range link.                                                                      |
| built  | `ota`            | 1341  | Over-the-air updates. HTTPS only, certificate-verified, with rollback on a failed self-test. |
| built  | `secure_channel` | 331   | AES-256-GCM sealing for wire frames, with replay rejection. Fail-secure.                     |
| never  | `video_streamer` | 307   | MJPEG over HTTP with a required access token. Never compiled.                                |
| built  | `wifi`           | 2820  | Station and AP management.                                                                   |
| built  | `zigbee`         | 812   | Zigbee coordinator/endpoint support.                                                         |

## Reading the "never" rows

`camera`, `intercom_audio` and `video_streamer` were written for the intercom
without an ESP-IDF toolchain or the hardware to point at. They are written
against the documented APIs and every one of them says so at the top of its
header. The first flash is their first test.

The logic that _could_ be tested was deliberately pulled out of them into
`doorbell` and `motion_detector`, which is why those two are ESP-IDF-free and
carry 24 tests between them.

## Adding a component

1. `components/<group>/<name>/` with `CMakeLists.txt`, `<name>.h`, `<name>.cpp`.
2. `idf_component_register(SRCS ... INCLUDE_DIRS "." REQUIRES ...)`. List only
   what you actually include — over-broad `REQUIRES` is how build times grow.
3. Name things per [`../CODING-STYLE.md`](../CODING-STYLE.md).
4. If it has logic rather than register writes, keep ESP-IDF out of it and add
   a suite to `tests/host`. That choice is what makes a component testable, and
   it has to be made when the component is written — not after.
