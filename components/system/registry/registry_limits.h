/*
 * =============================================================================
 * FILE:        registry_limits.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — capacity limits, and the RAM they cost.
 *
 * Kept in one header so the trade-off is visible in one place. v1's limits
 * (16 devices, 8 rooms, 4 devices per room) were a consequence of MAC-based
 * addressing making every table entry expensive; a 2-byte UID makes them
 * cheap enough to raise properly.
 *
 * =============================================================================
 * RAM BUDGET (main controller, ESP32 with 520 KB SRAM)
 * =============================================================================
 *
 * Measured with sizeof(), not estimated — see tests/host, which prints these
 * if you build /tmp/ram.cpp against the headers.
 *
 *     Device directory   256 x  72 B = 18.0 KB
 *     Room directory      64 x  42 B =  2.6 KB
 *     Mode overrides     512 x  17 B =  8.5 KB
 *     Mode state cache   256 x  19 B =  4.8 KB
 *     One resident mode         390 B =  0.4 KB
 *     Scene rules        128 x 126 B = 15.8 KB
 *     Scheduled tasks     64 x 100 B =  6.2 KB
 *                                     --------
 *                                      56.3 KB  of 520 KB SRAM
 *
 * Only the main controller carries all of it. A room controller uses the
 * MAX_LOCAL_* limits below and a leaf device carries none of these tables at
 * all — a smart light has no directory, no modes and no rules.
 *
 * Room membership costs nothing: a device records its room and a room holds
 * no list, so "the devices in room X" is a query rather than a second table.
 * See ADR 0005.
 *
 * The whole set of room *modes* is deliberately absent: 64 rooms x 16 modes x
 * ~390 B is ~400 KB, far more than the part has. They live in NVS and exactly
 * one is loaded at a time when applied — see room_modes.h.
 *
 * ModeOverride and CachedState use uint32 millisecond timestamps rather than
 * the int64 microseconds used elsewhere. At 512 and 256 resident entries, the
 * wider type plus its alignment padding would cost ~11 KB to store values
 * only ever used for display and staleness checks.
 *
 * A room controller uses the smaller ROOM_* limits below, since it only ever
 * tracks the devices in its own room.
 *
 * =============================================================================
 */

#ifndef REGISTRY_LIMITS_H
#define REGISTRY_LIMITS_H

/* ─── Main controller ────────────────────────────────────────────────────── */

/** Devices in the whole home. 2-byte UIDs allow 65k; RAM is the real cap. */
#define MAX_DEVICES                 256

/** Rooms in the home. */
#define MAX_ROOMS                   64

/** Devices assignable to a single room. */
#define MAX_DEVICES_PER_ROOM        32

/** Named modes per room (3 built-ins + user-defined). */
#define MAX_MODES_PER_ROOM          16

/** Live user overrides tracked across all rooms, for mode snap-back. */
#define MAX_DEVICE_OVERRIDES        512

/** Scene rules. */
#define MAX_RULES                   128

/** Scheduled tasks. */
#define MAX_TASKS                   64

/** Devices held in the pairing queue awaiting user confirmation. */
#define MAX_PAIRING_CANDIDATES      16

/* ─── Room controller ────────────────────────────────────────────────────── */

/** Devices a single room controller manages directly. */
#define MAX_LOCAL_DEVICES           64

/** Scene rules on a room controller (its own devices only). */
#define MAX_LOCAL_RULES             32

/** Scheduled tasks on a room controller. */
#define MAX_LOCAL_TASKS             32

/* ─── Naming ─────────────────────────────────────────────────────────────── */

/** Device name buffer, including terminator. */
#define REGISTRY_NAME_LEN           32

/** Room name buffer, including terminator. */
#define ROOM_NAME_LEN               32

/** Mode name buffer, including terminator. */
#define MODE_NAME_LEN               32

/* ─── Timing ─────────────────────────────────────────────────────────────── */

/** Heartbeat interval. Long, because suppression makes it near-free. */
#define HEARTBEAT_INTERVAL_MS       120000      /* 2 minutes */

/**
 * Identical heartbeats before a device is told to stop sending.
 * Five at two minutes each means ten minutes of genuinely unchanged state.
 */
#define HEARTBEAT_SUPPRESS_AFTER    5

/**
 * Silence before a device is presumed offline.
 *
 * Two and a half missed beats. Tighter than that and a single dropped frame
 * marks a healthy device dead; looser and a genuinely dead one lingers on
 * the dashboard. Suppressed devices are exempt — they are silent on purpose.
 */
#define DEVICE_OFFLINE_MS           300000      /* 5 minutes */

#endif /* REGISTRY_LIMITS_H */
