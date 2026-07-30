# Architecture decision records

Short notes on decisions that were not obvious, written at the time they were
made. The point is the **reasoning**, not the outcome — the outcome is visible
in the code, the reasoning is not.

Write one when a choice will look arbitrary or wrong to someone reading the
code later. Skip it when the code speaks for itself.

Format: context, decision, consequences. Keep it to a page.

| ADR                                             | Decision                                       | Status   |
| ----------------------------------------------- | ---------------------------------------------- | -------- |
| [0001](0001-uid-addressing.md)                  | Address devices by assigned UID, not MAC       | Accepted |
| [0002](0002-float32-sensor-values.md)           | Sensor values are float32 end to end           | Accepted |
| [0003](0003-packet-discriminator.md)            | Every frame carries a packet-type byte         | Accepted |
| [0004](0004-single-device-api.md)               | cloud-backend is the only device API           | Accepted |
| [0005](0005-one-sided-room-membership.md)       | A device knows its room; a room has no list    | Accepted |
| [0006](0006-incremental-firmware-formatting.md) | clang-format on changed files only             | Accepted |
| [0007](0007-homekit-via-home-assistant.md)      | HomeKit through Home Assistant, not native HAP | Accepted |
