# Tests

## Firmware host tests — `tests/host/`

Unity-based unit tests for the pure-logic ecosystem components
(message_protocol, device_registry, scene_engine), compiled with the **host**
compiler — no ESP toolchain or hardware needed. These replace the
flash-and-watch harnesses in `examples/` for logic coverage.

```bash
cd tests/host && make        # build + run all three suites
```

The real component sources are compiled as-is; only four things are faked
(see `stubs/`): esp_log → printf, esp_read_mac → fixed test MAC,
esp_timer → test-controllable clock, FreeRTOS mutex/timers → no-ops with a
manual `test_timer_fire_all()`. Transports are per-test capture lambdas so
tests assert on the exact 32-byte wire packets.

## cloud-backend tests — `cloud-backend/tests/`

```bash
cd cloud-backend && pip install -r requirements.txt pytest httpx
pytest -q          # 44 tests: auth, devices, telemetry, OTA, websocket
```

Each test gets a fresh in-memory SQLite DB (see `conftest.py`).

## admin-panel tests — `admin-panel/tests/`

```bash
cd admin-panel && npm install
npm test           # 17 tests via node:test (no extra deps)
```

The ESP32 heartbeat endpoint is exercised through the mock controller in
`admin-panel/tools/mock-cloud.js`, which serves the cloud backend's `/fleet`
endpoint so the panel's mirror can be tested without the real service (also
runnable standalone: `node tools/mock-cloud.js --port 8000 --devices 12`).
Tests use a throwaway DB via the `ADMIN_DB_PATH` env var.
