# 3. Every frame carries a packet-type byte

**Status:** Accepted
**Date:** 2026-07-29

## Context

The v2 design document specified four packet shapes — message, ACK,
announcement, heartbeat — that all began with the same magic bytes and a
source UID, with no field distinguishing them.

A receiver could not tell which struct it had. Length was not enough to
disambiguate: the message and heartbeat frames are the same size.

## Decision

Byte 2 of every frame is a `PacketType`, byte 3 is the protocol version. The
preamble is:

```
[0] 0xAA   [1] 0x55   [2] PacketType   [3] 0x02
```

`protoInspect()` validates magic, version and declared length before anything
casts the buffer to a struct.

## Consequences

- The packet is 22 bytes, not the 20 originally sketched. The two bytes buy
  unambiguous dispatch and a version field, which is what makes a future v3
  able to reject v2 frames cleanly rather than misparse them.
- `params` lands at offset 12, which is 4-byte aligned — a happy side effect
  that makes `float32` reads naturally aligned.
- Frames from a different protocol major are rejected with a distinct error
  (`BAD_VERSION`) rather than being read as corrupt.
