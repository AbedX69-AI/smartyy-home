# Protocol v2

**Status:** implemented in `components/system/protocol/`, not yet wired into
the device firmwares
**Version byte:** `0x02`
**Tests:** `tests/host/test_protocol_v2.cpp` (36 cases)

---

## Why v2 exists

v1 addressed devices by their 6-byte MAC in a 32-byte packet. Three problems
followed from that:

1. **12 of 32 bytes were addressing.** Source and destination MACs alone.
2. **Identity was hardware.** Replacing a dead board changed the device's
   identity, so every controller, scene and room assignment that referenced it
   broke.
3. **One flat command space.** `SET_LEVEL` meant the same thing whether the
   target was a light or a thermostat, so a controller could not validate a
   command against what the target actually was.

v2 addresses devices by an assigned 2-byte UID and splits "what kind of device
is this" (`DeviceType`) from "what should it do" (a per-type function code).

```
v1:  [magic 4][type 1][cmd 1][seq 2][src MAC 6][dst MAC 6][len 1][status 1][payload 10]  = 32 B
v2:  [magic 2][ptype 1][ver 1][src UID 2][dst UID 2][dtype 1][func 1][seq 1][len 1][params 10]  = 22 B
```

---

## Frame layout

Every frame opens with the same 4-byte preamble:

```
[0] 0xAA   [1] 0x55   [2] PacketType   [3] 0x02
```

### Why the preamble carries a packet type

The original design sketch had four packet structs that all began with magic
and a source UID, and no field distinguishing them. A receiver could not tell
a heartbeat from a command without guessing from the byte count — and two of
the four were the same length. `packet_type` at byte 2 fixes that.

This is also why the packet is **22 bytes and not 20**: the discriminator and
version byte cost two, and `params` stays at 10 so two `float32` sensor
readings fit exactly.

### MessagePacket — 22 bytes

| Offset | Size | Field           | Notes                  |
| ------ | ---- | --------------- | ---------------------- |
| 0–1    | 2    | `magic`         | `0xAA 0x55`            |
| 2      | 1    | `packet_type`   | `0x01`                 |
| 3      | 1    | `version`       | `0x02`                 |
| 4–5    | 2    | `src_uid`       | little-endian          |
| 6–7    | 2    | `dst_uid`       | `0x0000` = broadcast   |
| 8      | 1    | `device_type`   | type of the **target** |
| 9      | 1    | `function_code` | valid for that type    |
| 10     | 1    | `seq_id`        | matched by the ACK     |
| 11     | 1    | `param_len`     | 0–10                   |
| 12–21  | 10   | `params`        | 4-byte aligned         |

`params` starting at offset 12 is deliberate: 12 is divisible by 4, so a
`float32` at `params[0]` or `params[4]` is naturally aligned.

### Other frames

| Frame                | Size    | Purpose                                 |
| -------------------- | ------- | --------------------------------------- |
| `AckPacket`          | 12 B    | Acknowledges one `MessagePacket`        |
| `AnnouncementPacket` | 24 B    | "I exist", broadcast while unpaired     |
| `HeartbeatPacket`    | 22 B    | Periodic status, suppressible           |
| `DeviceListPacket`   | 10 + 4n | Room controller's inventory, fragmented |

Largest frame is a full `DeviceListPacket` at 138 bytes, comfortably inside
ESP-NOW's 250-byte payload.

---

## UIDs

| Range           | Meaning                                     |
| --------------- | ------------------------------------------- |
| `0x0000`        | Broadcast on send; "unassigned" on announce |
| `0x0001–0x00FF` | Reserved for controllers                    |
| `0x0100–0xFFFE` | Assignable to devices and rooms             |
| `0xFFFF`        | Sentinel: "no room" / "no main controller"  |

A device's UID lives in NVS (`DeviceIdentity`). Replacing failed hardware is a
re-flash plus a UID write, not a re-pair of everything that knew the old MAC.

Rooms draw from the same space so a room controller can be addressed both as a
device and as a room without collision.

---

## Sensor values are float32

Temperature, humidity and lux travel as IEEE-754 `binary32`, little-endian,
end to end — wire, API and app.

v1 was inconsistent here and it was a real bug: humidity was sent as
`uint16 × 100` while receivers decoded four bytes as a float, and temperature
was sent as `int16 REPORT_TEMP` while listeners cached `float
REPORT_TEMPERATURE`. Readings were silently garbage.

Fixed-point would be two bytes smaller per reading. That is not worth a second
encoding convention to get wrong, and it is why `params` is 10 bytes: two
`float32` readings fit in one frame.

Always use `protoPutF32()` / `protoGetF32()`. They `memcpy`, so they stay
correct when a radio driver hands you an unaligned buffer.

---

## Function codes

Codes are scoped by device type. `FnLight::ON` and `FnLock::LOCK` are both
`0x01`, which is fine because the packet carries `device_type` alongside
`function_code`.

`0xE0–0xFF` is reserved for **universal** functions valid on every type
(`PING`, `IDENTIFY`, `FACTORY_RESET`, `PAIR_DEVICE`, `QUERY_STATE`,
`STATE_RESPONSE`, `WAKE_POLL`, …). Never reuse those in a per-type table.

A message is a **state report** — routed to the state handler and never ACKed
— if its function is `STATE_RESPONSE`, or if it is one of the sensor
`REPORT_*` codes. That decision lives in one place, `fnIsStateReport()`, so
the two paths cannot drift apart as codes are added.

---

## Transport fallback

`Protocol::send()` tries the peer's last-known-good transport, then walks the
rest in order, skipping any the peer never advertised and any whose radio is
down:

```
default transport ──── ACK within 3s? ──── done, nothing else tried
       │
     timeout
       ▼
ESP-NOW → BLE → WiFi → LoRa → Zigbee     (unsupported/down ones skipped)
       │
  all failed → ESP_ERR_TIMEOUT
```

Capped at 5 attempts total.

**A rejection stops the chain.** If the peer answers with `BUSY` or
`BAD_PARAMS`, its radio demonstrably works — the _command_ was refused.
Walking on to four more transports would collect the same refusal four more
times and burn twelve seconds doing it.

A peer that has never announced reports `supported_transports == 0`. That is
read as "unknown, try anything that is up", not "supports nothing" — otherwise
a device would be unreachable until it happened to announce.

### Threading

`send()` **blocks** the calling task until an ACK arrives or the chain is
exhausted. Call it from an application task, never from a radio RX callback:
`ingest()` is what feeds ACKs back in, so a blocked RX path guarantees every
attempt times out.

One unicast is outstanding at a time, serialised by a mutex.
`sendNoAck()` and `broadcast()` never block.

---

## Encryption

Once a network key is provisioned, every frame is sealed with AES-256-GCM and
every inbound frame must authenticate. Unauthenticated frames are dropped —
fail-secure, the same contract v1 established.

**One exception: a plaintext `AnnouncementPacket` is accepted.**

A factory-fresh device has no network key. On an encrypted network its
announcements would be dropped and it could never be paired at all. The
announcement is safe to accept in the clear because it carries no secrets and
confers no authority — it says "a LIGHT exists and wants to pair", nothing
more, and every command that follows still has to authenticate.

**The key is never sent over the air.** Provision it out of band: at flash
time, or through the controller's setup portal. Shipping it over a plaintext
pairing exchange would hand it to anyone listening.

---

## Migration from v1

The two wire formats are mutually unintelligible — different magic, different
length, different addressing. There is no compatibility mode and there should
not be one.

Upgrading means flashing every device and re-pairing. On a POC with a handful
of nodes that is minutes of work; a translation layer would be permanent
complexity to avoid it.

v1 is gone. All six device firmwares are on v2, and the components that
implemented v1 — `message_protocol`, `device_registry`, `room_registry`,
`scene_engine`, `scheduler`, `auto_pair` and `provision_portal` — were deleted
along with their host tests. Git history is the only place they still exist.

---

## Adding a device type

1. Add the value to `DeviceType` in `protocol_types.h`. **Never renumber an
   existing entry** — the values are on the wire.
2. Add an `Fn<Type>` enum for its functions, staying below `0xE0`.
3. Document its `STATE_RESPONSE` payload in a comment beside the enum.
4. Add the name to `deviceTypeName()` and `functionName()` in
   `protocol_types.cpp`.
5. If it reports sensor data, extend `fnIsStateReport()`.
6. Add a case to `test_protocol_v2.cpp`.

---

## Files

| File                     | Contents                                                    |
| ------------------------ | ----------------------------------------------------------- |
| `protocol_types.h`       | Device types, function codes, transports, ACK status        |
| `protocol_packet.h`      | Wire structs, parser, builders — header-only, host-testable |
| `protocol.h/.cpp`        | Send, receive, ACK matching, fallback chain, encryption     |
| `device_identity.h/.cpp` | This device's persistent UID, name, room links              |

`protocol_packet.h` deliberately has no ESP-IDF dependency so the host test
suite links it directly.
