# 1. Address devices by assigned UID, not MAC

**Status:** Accepted
**Date:** 2026-07-29

## Context

Protocol v1 addressed every device by its 6-byte WiFi MAC. That meant:

- 12 of every 32-byte packet were source and destination addresses.
- A device's identity _was_ its hardware. Replacing a dead board changed the
  identity, so every controller entry, room assignment and scene rule that
  referenced it silently pointed at nothing.
- The registry had to store and compare 6-byte keys everywhere, which is what
  kept its limits so low (16 devices, 8 rooms, 4 devices per room).

## Decision

Devices are addressed by an assigned 2-byte UID, stored in NVS and handed out
by the controller during pairing.

- `0x0000` is broadcast on send, "unassigned" on announce.
- `0x0001`–`0x00FF` is reserved for controllers.
- `0x0100`–`0xFFFE` is assignable.
- `0xFFFF` is the "none" sentinel.

The link-layer MAC is still needed for unicast on ESP-NOW and BLE, but it is
now a **cache**, learned from observed traffic and never persisted, rather than
the identity.

## Consequences

- Replacing failed hardware is a re-flash plus a UID write. Rooms, names,
  scenes and modes all survive.
- Packet addressing drops from 12 bytes to 4.
- Limits rise to 256 devices / 64 rooms / 32 per room at ~33 KB of RAM.
- Rooms and devices share one UID space, so a room controller can be addressed
  as both without collision.
- The wire format is incompatible with v1. There is no translation layer — see
  ADR 0003 and the migration section of PROTOCOL-V2.md.
