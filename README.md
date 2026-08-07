# Smartyy Home

A DIY smart-home ecosystem built from scratch on ESP32: a custom wireless
protocol, seven device firmwares, a cloud API, a phone app, and an ops panel.

**Status: proof of concept.** It works and it is tested, but it is not a
product — no certification, no manufacturing, no warranty. The priorities are
"actually works" and "well documented", in that order.

---

## What is actually here

| Piece            | Language            | State                                                                     |
| ---------------- | ------------------- | ------------------------------------------------------------------------- |
| `components/`    | C++ / ESP-IDF       | 38 reusable modules — hardware drivers, wireless stacks, system services  |
| `devices/`       | C++ / ESP-IDF       | 7 buildable firmwares (see below)                                         |
| `cloud-backend/` | Python / FastAPI    | Device + app API: auth, claiming, telemetry, OTA, WebSocket, guest access |
| `admin-panel/`   | Node / Express      | Internal ops tool: customers, installations, support tickets              |
| `phone-app/`     | React Native / Expo | Login, pairing, room control, scenes, energy, sharing, OTA                |
| `examples/`      | C++                 | Hardware bring-up sketches and integration harnesses                      |
| `tests/`         | C++ / Python        | Host unit tests, load tests                                               |

Roughly 47k lines of firmware, 2k of Python, 3k of app JavaScript.

### Devices

| Device            | Chip     | Firmware                                              |
| ----------------- | -------- | ----------------------------------------------------- |
| `controller`      | ESP32-S3 | Main hub — touchscreen, encoders, whole-house control |
| `room-controller` | ESP32-S3 | Per-room controller, works standalone                 |
| `smart-light`     | ESP32-C6 | Dimmable / RGB lighting                               |
| `smart-socket`    | ESP32    | Switched outlet                                       |
| `garage-door`     | ESP32    | Door control with position sensing                    |
| `sensor-node`     | ESP32    | Temperature, humidity, motion, light                  |
| `intercom`        | ESP32-S3 | Doorbell: camera, two-way audio, door strike          |

All seven build. The intercom is the newest and the least proven: its button
and motion logic have host tests, but the camera, streaming and audio have
never been compiled or heard.

---

## Architecture

```
   ┌─────────────┐        ESP-NOW / BLE / WiFi / LoRa / Zigbee
   │ Main        │◄──────────────────────────────────────────┐
   │ Controller  │                                           │
   └──────┬──────┘                                           │
          │                                            ┌─────┴──────┐
          │  ┌──────────────┐                          │  Devices   │
          ├──┤ Room         │◄─────────────────────────┤  lights,   │
          │  │ Controller   │                          │  sockets,  │
          │  └──────────────┘   (works with no main)   │  sensors…  │
          │                                            └────────────┘
          │ WiFi
          ▼
   ┌─────────────┐   REST + WebSocket   ┌───────────┐
   │ cloud-      │◄────────────────────►│ phone app │
   │ backend     │                      └───────────┘
   └──────┬──────┘
          │ GET /fleet  (read-only)
          ▼
   ┌─────────────┐
   │ admin-panel │  support staff
   └─────────────┘
```

Local control never depends on the cloud. The backend adds accounts, remote
access, telemetry history and OTA hosting on top of a system that already
works on its own.

Worth reading before changing anything:

- [`docs/protocol/PROTOCOL-V2.md`](docs/protocol/PROTOCOL-V2.md) — the wire
  protocol, and why it is shaped the way it is.
- [`docs/architecture/BACKEND-BOUNDARY.md`](docs/architecture/BACKEND-BOUNDARY.md)
  — which backend owns what, and why there are two.

Reference and operations:

- [`docs/reference/COMPONENTS.md`](docs/reference/COMPONENTS.md) — all 38
  components, and which have actually been run rather than merely compiled.
- [`docs/reference/DEVICES.md`](docs/reference/DEVICES.md) — all 7 firmwares.
- [`docs/guides/DEPLOYMENT.md`](docs/guides/DEPLOYMENT.md) — configuration,
  backups, and what to check when something breaks.
- [`docs/README.md`](docs/README.md) — the full index.

---

## Getting started

### Firmware

Needs ESP-IDF v5.3.2.

```bash
cd devices/smart-light
idf.py set-target esp32c6
idf.py build flash monitor
```

Each device directory is a self-contained IDF project that pulls shared code
from `components/` via `EXTRA_COMPONENT_DIRS`.

### Cloud backend

```bash
cd cloud-backend
pip install -r requirements.txt
cp .env.example .env            # then set real secrets
uvicorn app.main:app --reload   # docs at http://localhost:8000/docs
```

### Admin panel

```bash
cd admin-panel
npm install
cp .env.example .env            # SMARTYY_FLEET_KEY must match the backend
npm start                       # http://localhost:3000
```

Without a cloud backend running, fake one:

```bash
node tools/mock-cloud.js --port 8000 --devices 12
```

### Phone app

```bash
cd phone-app
npm install
npx expo start
```

---

## Tests

Everything runs without hardware.

```bash
make -C tests/host              # firmware unit tests (Unity, no ESP toolchain)
pytest cloud-backend/tests -q   # cloud backend
npm --prefix admin-panel test   # admin panel
npm --prefix phone-app test     # phone app
```

| Suite                 | Count | Covers                                                                                                                                                                                                           |
| --------------------- | ----- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `tests/host`          | 452   | Protocol v2 wire format, transport fallback, UID registries, pairing and install-code proof, modes, automation, doorbell, motion, relay parsing, config store, event log, notifications, deep sleep, anti-replay |
| `cloud-backend/tests` | 164   | Auth, devices, telemetry, OTA, push, guests, WebSocket isolation, device keys, migrations, shared state, headers, gateway relay, fleet, command vocabulary                                                       |
| `admin-panel/tests`   | 40    | CRUD, tickets, dashboard, fleet mirror, security headers, .env loading, role permissions                                                                                                                         |
| `phone-app/tests`     | 29    | Offline command queue, command vocabulary, relayable subset, circadian curve                                                                                                                                     |

`tests/load/` holds throughput tests; results in `tests/load/RESULTS.md`.

### Coverage

```bash
make -C tests/host coverage            # firmware (needs gcovr)
pytest cloud-backend/tests --cov=app   # cloud backend
```

Firmware **87%** of `components/system`; cloud backend **95%**. CI reports both
and gates on neither, deliberately — a coverage threshold rewards tests that
touch lines over tests that check behaviour, and this project has already been
bitten once by verification that measured the wrong property.

What is still uncovered is mostly honest:

- Allocation-failure paths (`ESP_ERR_NO_MEM` after a failed semaphore create)
  that cannot be reached without injecting a failing `malloc`.
- `Protocol::logFrame`, which formats packets for the debug log and asserts
  nothing.
- The hardware drivers, which are register writes with no host tests by design.
  They are excluded from the report rather than quietly averaged into it.

The number was worth chasing for what it exposed rather than for itself: the
HEARTBEAT and DEVICE_LIST ingest paths, every fire-and-forget transport
fallback, `sendAnnouncement`, and the pairing announce rate limiter had no test
touching them at all. Each new test was then checked by mutating the code it
covers and confirming it failed — a test that has never been seen to fail
proves nothing.

Two components that display code had kept out of reach are now covered too, by
stubbing what they draw through rather than by lifting their logic into a
testable copy — so what runs under test is what ships:

- **`notify`** (98%) — LVGL is stubbed, and the stub counts live objects, so a
  banner that is created without the previous one being freed fails a test
  instead of draining the heap of a panel that has been up for a week.
- **`sleep_manager`** (95%) — `esp_deep_sleep_start()` returns instead of
  ending the process, which is the only way to check that the pre-sleep
  callback runs _before_ it. One line later and it never runs at all: the
  device simply stops reporting and nothing anywhere says why.

### Linting

```bash
npx eslint .                              # JS
ruff check cloud-backend tests/load       # Python
clang-format -i <files you changed>       # C++
python3 tools/check-member-naming.py      # C++ member naming
python3 tools/install-code.py             # generate a house install code
cppcheck --enable=warning,portability components/ devices/
pre-commit install                        # run the fast checks on commit
```

`check-member-naming.py` exists because a repo-wide rename to `_snake_case`
renamed 228 member _declarations_ and missed their _uses_ — every one a
compile error, none caught, because the verification at the time checked that
structure and string literals survived. They had. It checked the wrong
property.

Firmware formatting is checked on changed files only — reformatting the
existing 120 files would rewrite ~15k lines that cannot be compile-verified
without hardware.

---

## Hardware

| Component                                                    | Used by                     |
| ------------------------------------------------------------ | --------------------------- |
| Displays: GC9A01, ILI9341, ST7789, SSD1306, SSD1357, e-paper | controller, room-controller |
| XPT2046 touch, PCA9548A I²C mux                              | controller                  |
| Rotary encoders, buttons, buzzer, vibration motor            | controllers                 |
| MAX98357 I²S amplifier                                       | audio                       |
| SK6812 / WS2812B addressable LEDs, MOSFET + PWM dimming      | smart-light                 |
| Relays                                                       | smart-socket, garage-door   |
| SX1262 LoRa                                                  | long-range links            |
| OV2640 camera, INMP441 mic, door strike relay                | intercom                    |

Enclosure STLs live in `../3d models/`.

---

## Security

- Wireless frames are sealed with AES-256-GCM once a network key is
  provisioned; unauthenticated frames are dropped. The one exception is an
  **unpaired** device's announcement — without it, a factory-fresh device could
  never join. It is limited to announcements whose UID is still unassigned: a
  device that already has a UID also already has the key. Allowing it for any
  announcement let an attacker with neither rewrite a paired device's stored
  transport mask and take it off the network.
- Pairing requires a **house install code**: a device proves it knows the code
  before a controller will even show it to the user. The code never goes on the
  air. Generate one with `python3 tools/install-code.py`. There is no default,
  on purpose.
- The network key is never sent over the air. Provision it out of band.
- Device secrets are minted by the backend and never returned by the ops API.
- Auth endpoints are rate limited; JWT secrets and service keys must be set in
  production (the app warns loudly on startup if they are still defaults).

See [`docs/SECURITY-HARDENING.md`](docs/SECURITY-HARDENING.md).

---

## Known gaps

Being honest about these is more useful than a green checklist:

- **Not compile-verified locally.** There is no ESP-IDF toolchain in the
  development sandbox, so firmware correctness rests on the host test suite and
  a syntax check against real IDF headers. The real `idf.py build` runs in
  GitHub Actions.
- **Voice control goes through Home Assistant.** The controller bridges every
  paired device to HA over MQTT; Siri, Alexa and Google all consume that
  rather than talking to the firmware. Native HomeKit (HAP) on the ESP32 was
  considered and rejected — see
  [ADR 0007](docs/architecture/decisions/0007-homekit-via-home-assistant.md).
- **Remote control needs claiming through a controller.** A device claimed
  straight from the app has no wireless address recorded, so nothing can relay
  to it. Claim through the controller (`POST /gateway/claim`) and the two
  identifier spaces are linked at the one moment both are known. The cloud
  warns about queued commands for an unlinked device rather than accumulating
  them silently.
- **Pairing authentication does not stop replay.** A device now proves it
  knows the house install code before it can become a pairing candidate, so
  the neighbour's light no longer reaches the accept prompt. But an attacker
  who captured a genuine announcement holds a valid proof and can retransmit
  it; if the real device is then switched off, they can take its place.
  Closing that needs a controller-chosen challenge, and `PAIR_DEVICE` has no
  room for one without a wire-format change. See
  [`docs/SECURITY-HARDENING.md`](docs/SECURITY-HARDENING.md).
- **Replay protection is lost on reboot.** Each receiver remembers the highest
  counter it has seen from each sender, in RAM. After a power cut those marks
  are gone and the first frame from each sender is accepted whatever its
  counter — so a captured "unlock" can be replayed across a power cycle. The
  fix needs the marks in flash without wearing NVS out; see
  [`docs/SECURITY-HARDENING.md`](docs/SECURITY-HARDENING.md).
- **A few commands still do not survive the away-from-home relay.** On the
  same network the app talks to devices directly and the whole protocol
  vocabulary is available; through the cloud it is narrower. `SET_COLOR_TEMP`
  is out because the only light firmware here answers `NOT_SUPPORTED` to it —
  relaying it would mean inventing a byte encoding with nothing to read it. The
  doorbell verbs are out because they carry media. Both ends now agree on the
  list rather than failing silently: the app can tell you before you press,
  the cloud answers 400, and three tests pin app, cloud and firmware to each
  other.
- **Push notifications are stubbed.** `phone-app/src/push/` needs real
  FCM/APNs credentials.
- **Redis is untested against a real server.** The shared-state backend that
  lets the API run multiple workers is covered by `fakeredis`, which implements
  the lists and pub/sub it uses but is not the real thing. Worth one run
  against an actual Redis before relying on it.

---

## Licence

MIT. See `LICENSE`.

**Contact:** abedx69@gmail.com
