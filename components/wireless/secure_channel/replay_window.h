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
 * WHAT THIS STILL DOES NOT SURVIVE
 * =============================================================================
 *
 * A reboot. The table lives in RAM, so after a power cut every sender is
 * unknown again and the first frame from each is accepted whatever its counter
 * — including one captured days earlier. For a lock that is a real attack:
 * capture an unlock, cut the power, replay.
 *
 * Fixing it needs the high-water marks in flash, and doing that safely means
 * choosing how often to write: too rarely and the window stays open, too often
 * and NVS wears out. That is a deliberate, separate change with its own risks,
 * and it is recorded in docs/SECURITY-HARDENING.md rather than bolted on here
 * where nothing could verify it.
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

private:
    struct Peer {
        uint32_t dev_id       = 0;
        uint64_t last_counter = 0;
        uint64_t last_seen_at = 0;  ///< Monotonic tick, for eviction order only
        bool used             = false;
    };

    Peer _peers[MAX_PEERS] = {};
    uint64_t _tick         = 0;  ///< Increments per admitted frame
    uint32_t _evictions    = 0;
};

#endif /* REPLAY_WINDOW_H */
