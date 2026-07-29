# 2. Sensor values are float32 end to end

**Status:** Accepted
**Date:** 2026-07-29

## Context

v1 was inconsistent about how sensor readings were encoded, and it was
producing wrong numbers in production:

- Humidity was sent as `uint16 × 100` but receivers decoded four bytes as a
  float.
- Temperature was sent as `int16 REPORT_TEMP` while listeners cached
  `float REPORT_TEMPERATURE`.

Both mismatches were silent. The readings were garbage, not missing.

The alternative considered was to standardise on fixed-point `int16 × 100`,
which is two bytes smaller per reading and has ample precision (0.01 °C).

## Decision

Temperature, humidity and lux are IEEE-754 `binary32`, little-endian,
everywhere: wire, database, API and app. No scaling anywhere in the stack.

## Consequences

- Two bytes larger per reading than fixed-point. Irrelevant on ESP-NOW's
  250-byte payload; negligible even on LoRa.
- `params` is sized at 10 bytes precisely so two `float32` readings fit in one
  frame. This is why the packet is 22 bytes rather than smaller.
- There is exactly one encoding convention, so there is nothing to get wrong
  on either side.
- Access goes through `protoPutF32()` / `protoGetF32()`, which `memcpy` rather
  than cast — a radio driver may hand us an unaligned buffer, and Xtensa traps
  on unaligned 32-bit loads.
