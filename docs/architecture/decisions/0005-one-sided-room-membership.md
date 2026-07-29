# 5. A device knows its room; a room has no device list

**Status:** Accepted
**Date:** 2026-07-29

## Context

v1's registries maintained membership on both sides: each device recorded its
room, and each room held an array of device slots.

Every add, remove, move and delete had to update both structures in lockstep.
Any path that missed one left a device sitting in a room that did not think it
owned it, or a room pointing at a slot that had been reused by something else.

## Decision

`DeviceEntry.room_uid` is the only representation of membership. "The devices
in room X" is a query over the device directory.

## Consequences

- The two-sided desync bug is unrepresentable rather than merely unlikely.
- Moving a device between rooms is a single write.
- Deleting a room detaches its devices instead of deleting them — losing a room
  must never cost the user their pairings.
- Listing a room is an O(n) scan over at most 256 entries. Not free, but
  nowhere near hot enough to matter, and it saves ~4 KB of resident RAM.
- Room capacity (`MAX_DEVICES_PER_ROOM`) is enforced in `RoomDirectory`, where
  the concept lives, not in `DeviceDirectory::setRoom()`.
