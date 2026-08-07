/*
 * =============================================================================
 * FILE:        replay_window.h
 * PROJECT:     Smartyy Home
 * VERSION:     1.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Anti-replay bookkeeping for SecureChannel.
 *
 * Split out of secure_channel.cpp because it is the half with the logic and no
 * cryptography in it. SecureChannel itself needs mbedTLS and NVS, so it is
 * stubbed in every host suite and nothing has ever run its real code — which is
 * how a fail-open in this table went unnoticed. Here it is plain arithmetic
 * over a fixed array, so it can be tested on an ordinary machine.
 *
 * =============================================================================
 * WHAT IT IS FOR
 * =============================================================================
 *
 * Every sender stamps its frames with a counter that only ever goes up. A
 * receiver remembers the highest it has seen from each sender and refuses
 * anything at or below it, so a frame captured off the air cannot be sent again
 * to repeat the action it carried. That matters most for the commands where
 * repeating them is the attack: unlocking a door, opening a garage.
 *
 * This is checked only *after* the GCM tag has verified, so the sender id and
 * counter are already known to be authentic. An attacker cannot invent a new
 * sender to get a fresh slot.
 *
 * =============================================================================
 * WHEN THE TABLE IS FULL
 * =============================================================================
 *
 * It used to accept the frame and record nothing. That is fail-open, and worse
 * than it sounds: the sender was never given a slot, so *every* frame from it
 * afterwards also skipped the check. In a house with more devices than slots,
 * the extra devices quietly had no replay protection at all — permanently, not
 * just once. The registry allows 256 devices and the table held 32.
 *
 * It now evicts the least recently heard sender instead. A device that is
 * talking keeps its slot; one that has gone quiet loses it, and if it comes
 * back it starts fresh — which is the same position a receiver is in at boot.
 * The table is also sized past any plausible house, so eviction should never
 * happen; it is a graceful edge rather than a mechanism.
 *
 * =============================================================================
 * SURVIVING A REBOOT
 * =============================================================================
 *
 * The table used to live only in RAM, so a power cut wiped every mark and the
 * first frame from each sender was admitted whatever its counter — including
 * one captured days earlier. Capture an unlock, cut the power, replay.
 *
 * The marks are now written to flash, which forces a choice about how often.
 * Writing on every frame is correct and destroys NVS. Writing rarely leaves a
 * window. There is no third option that keeps both, so the window is explicit,
 * bounded and named: PERSIST_INTERVAL_US.
 *
 * The obvious trick from the send side does NOT work here. A sender reserves a
 * block of counters ahead of itself so it can never reuse one after an unclean
 * reboot. A receiver cannot do the same in reverse — writing down
 * `last_seen + block` and refusing anything below it would reject the sender's
 * next genuine frames until its counter climbed past that mark, which at one
 * heartbeat every few seconds is the better part of an hour of silence. So the
 * mark stored is the exact one seen, and staleness is bounded by time instead.
 *
 * What that leaves: after an *unclean* power loss, frames from the last
 * PERSIST_INTERVAL_US before it can be replayed once each. A clean shutdown
 * flushes, so it applies to power cuts and crashes, not to reboots the device
 * chose. Shortening the interval shrinks the window and costs flash life
 * linearly; the default trades a few minutes of exposure for a write rate NVS
 * can sustain for years.
 *
 * Serialisation and the decision of when to write both live here, in plain
 * arithmetic over a fixed array, so they can be tested on an ordinary machine.
 * SecureChannel does the NVS calls and nothing else.
 *
 * =============================================================================
 */

#ifndef REPLAY_WINDOW_H
#define REPLAY_WINDOW_H

#include <cstddef>
#include <cstdint>

/**
 * @brief Per-sender monotonic counter check.
 *
 * Sized past any plausible installation. The registry allows 256 devices; a
 * receiver only ever hears from those it shares a network with, but the cost of
 * a slot is 24 bytes and the cost of running out used to be silent loss of
 * replay protection, so it is sized generously on purpose.
 */
class ReplayWindow {
public:
    static constexpr size_t MAX_PEERS = 64;

    /**
     * @brief Test @p counter from @p dev_id and record it if it is accepted.
     *
     * @return true if the frame is new, false if it repeats or predates one
     *         already seen from that sender.
     */
    bool admit(uint32_t dev_id, uint64_t counter);

    /** @brief Forget every sender. Equivalent to a reboot. */
    void clear();

    /** @brief How many senders are currently tracked. */
    size_t tracked() const;

    /** @brief Highest counter recorded for @p dev_id, or 0 if untracked. */
    uint64_t lastCounter(uint32_t dev_id) const;

    /** @brief True if @p dev_id currently holds a slot. */
    bool isTracked(uint32_t dev_id) const;

    /** @brief How many senders have been evicted to make room. */
    uint32_t evictions() const { return _evictions; }

    /* ─── Surviving a reboot ─────────────────────────────────────────── */

    /**
     * How long a mark may sit unwritten.
     *
     * The replay window after an unclean power loss, and the flash write rate,
     * are the same number seen from two sides. Five minutes is roughly 100k
     * writes a year — inside what NVS wear levelling handles comfortably —
     * against an exposure short enough that an attacker has to already be
     * positioned when the power goes.
     */
    static constexpr int64_t PERSIST_INTERVAL_US = 5LL * 60 * 1000000;

    /** Bytes one serialised peer occupies: dev_id(4) + last_counter(8). */
    static constexpr size_t PEER_BYTES = 12;

    /** Bytes a full snapshot occupies: version(1) + count(1) + peers. */
    static constexpr size_t BLOB_BYTES = 2 + MAX_PEERS * PEER_BYTES;

    /** @brief True if a mark has changed since the last markPersisted(). */
    bool isDirty() const { return _dirty; }

    /**
     * @brief Should the caller write a snapshot now?
     *
     * True only when something has changed *and* the interval has passed, so a
     * quiet network costs no writes at all and a busy one costs one per
     * interval rather than one per frame.
     */
    bool shouldPersist(int64_t now_us) const;

    /**
     * @brief Copy the table into @p out.
     * @return Bytes written, or 0 if @p max is smaller than BLOB_BYTES.
     */
    size_t serialise(uint8_t* out, size_t max) const;

    /**
     * @brief Replace the table from a snapshot made by serialise().
     *
     * Refuses anything it does not recognise rather than half-loading it: a
     * receiver with no marks is merely back where it started, but one with
     * marks that are wrong could reject every genuine frame from a device
     * indefinitely.
     *
     * @return true if the snapshot was applied.
     */
    bool deserialise(const uint8_t* in, size_t len);

    /** @brief Record that a snapshot was written at @p now_us. */
    void markPersisted(int64_t now_us);

private:
    struct Peer {
        uint32_t dev_id       = 0;
        uint64_t last_counter = 0;
        uint64_t last_seen_at = 0;  ///< Monotonic tick, for eviction order only
        bool used             = false;
    };

    /** Snapshot format. Bumped if the layout below ever changes, so an old
     *  blob is refused rather than misread. */
    static constexpr uint8_t BLOB_VERSION = 1;

    Peer _peers[MAX_PEERS]   = {};
    uint64_t _tick           = 0;  ///< Increments per admitted frame
    uint32_t _evictions      = 0;
    bool _dirty              = false;
    int64_t _last_persist_us = 0;
};

#endif /* REPLAY_WINDOW_H */
