# Coding style

One convention per thing. Where the codebase had more than one, the majority
in the actively-developed layers won.

Formatting (indent, braces, line length) is not discussed here — that is
`.clang-format`, `ruff format` and `prettier`, and it is enforced. This file is
about **naming**, which no formatter can decide for you.

---

## C++ (firmware)

| Thing                          | Convention          | Example                                                     |
| ------------------------------ | ------------------- | ----------------------------------------------------------- |
| Types: class, struct, enum     | `PascalCase`        | `DeviceDirectory`, `PairCandidate`, `AckStatus`             |
| Enum values                    | `UPPER_SNAKE`       | `AckStatus::BAD_PARAMS`, `DeviceType::SMART_LIGHT`          |
| Functions and methods          | `camelCase`         | `sendHeartbeat()`, `protoPutF32()`, `isLocalDevice()`       |
| Private / protected members    | `_snake_case`       | `_room_uid`, `_last_seen_us`, `_ready`                      |
| Public struct fields           | `snake_case`        | `pkt.src_uid`, `entry.device_type`                          |
| Locals and parameters          | `snake_case`        | `const uint8_t pct`, `uint16_t room_uid`                    |
| Constants, `constexpr`, macros | `UPPER_SNAKE`       | `MAX_DEVICES`, `PROTO_PARAM_MAX`, `PIN_RELAY`               |
| Files                          | `snake_case.cpp/.h` | `room_controller.cpp`, `device_identity.h`                  |
| Namespaces                     | none                | the codebase does not use them; `enum class` already scopes |

### Why `_snake_case` for members

Two reasons, and the second is the one that matters.

**It is already the majority.** 197 members in `components/system/` and
`components/wireless/` versus 232 bare-camelCase, almost all of the latter
concentrated in the older `components/hardware/` drivers. The code being
actively worked on already looked like this.

**It makes shadowing impossible.** A driver with a member `pin` and a
constructor parameter `pin` compiles silently and does the wrong thing:

```cpp
// Before — which 'pin' is this?
Relay::Relay(gpio_num_t pin) { pin = pin; }        // assigns the parameter to itself

// After — the compiler cannot confuse them
Relay::Relay(gpio_num_t pin) { _pin = pin; }
```

That class of bug does not announce itself. Removing the possibility is worth
more than the churn of renaming.

### Marker interfaces

- `_ready`, `_initialized` — set once `begin()` has succeeded. Every component
  that can be used before initialisation has one and checks it.
- `*_us` / `*_ms` suffixes on timestamps and durations, always. A bare
  `timeout` is an invitation to pass the wrong unit.

---

## Python (cloud-backend)

Standard PEP 8, enforced by `ruff`:

| Thing                    | Convention      | Example                           |
| ------------------------ | --------------- | --------------------------------- |
| Classes, Pydantic models | `PascalCase`    | `FleetDevice`, `TokenOut`         |
| Functions, variables     | `snake_case`    | `device_health()`, `owner_ids`    |
| Constants                | `UPPER_SNAKE`   | `FLEET_HEADER`                    |
| Modules                  | `snake_case.py` | `fleet.py`, `device_directory.py` |

---

## JavaScript (admin panel, phone app, website)

| Thing                     | Convention      | Example                          |
| ------------------------- | --------------- | -------------------------------- |
| Classes, React components | `PascalCase`    | `HomeScreen`, `AppState`         |
| Functions, variables      | `camelCase`     | `startFleetSync()`, `lastSeen`   |
| Constants                 | `UPPER_SNAKE`   | `DEFAULT_INTERVAL_MS`            |
| Files: React components   | `PascalCase.js` | `DeviceDetailScreen.js`          |
| Files: everything else    | `kebab-case.js` | `fleet-sync.js`, `mock-cloud.js` |

Database columns and JSON payload keys are `snake_case`, because they cross the
boundary into Python and C++ where that is the convention. A JS object built
from a SQL row keeps the row's naming rather than translating it twice.

---

## Wire format naming is frozen

Field names in `protocol_packet.h` and the `Fn*` enums appear in
`docs/protocol/PROTOCOL-V2.md` and in the phone app's parsing. Renaming one is
a documentation change as well as a code change. Enum _values_ are on the wire
and must never be renumbered — see CONTRIBUTING.md.
