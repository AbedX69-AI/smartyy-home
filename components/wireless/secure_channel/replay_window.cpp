/*
 * replay_window.cpp — see replay_window.h for why this is its own file.
 */

#include "replay_window.h"

bool ReplayWindow::admit(uint32_t dev_id, uint64_t counter) {
    Peer* known     = nullptr;
    Peer* free_slot = nullptr;
    Peer* oldest    = nullptr;

    for (auto& p : _peers) {
        if (p.used && p.dev_id == dev_id) {
            known = &p;
            break;
        }
        if (!p.used) {
            if (free_slot == nullptr) {
                free_slot = &p;
            }
        } else if (oldest == nullptr || p.last_seen_at < oldest->last_seen_at) {
            oldest = &p;
        }
    }

    if (known != nullptr) {
        /* Equal counts as a replay: a counter is consumed by the frame that
         * carried it, so seeing it twice means the second one is a copy. */
        if (counter <= known->last_counter) {
            return false;
        }
        known->last_counter = counter;
        known->last_seen_at = ++_tick;
        _dirty              = true;
        return true;
    }

    /*
     * A sender we have not heard from. There is nothing to compare against, so
     * the frame is admitted and becomes the baseline — the same position a
     * receiver is in immediately after boot.
     */
    Peer* slot = free_slot;
    if (slot == nullptr) {
        /*
         * Full. Evict the sender heard from longest ago rather than admitting
         * this one untracked: an untracked sender is not merely unchecked for
         * this frame, it is unchecked for every frame it ever sends afterwards,
         * because it never gets a slot to be checked against.
         */
        slot = oldest;
        if (slot == nullptr) {
            return true; /* MAX_PEERS == 0; not reachable as configured */
        }
        _evictions++;
    }

    slot->used         = true;
    slot->dev_id       = dev_id;
    slot->last_counter = counter;
    slot->last_seen_at = ++_tick;
    _dirty             = true;
    return true;
}

void ReplayWindow::clear() {
    for (auto& p : _peers) {
        p = Peer{};
    }
    _tick      = 0;
    _evictions = 0;
    /* A cleared table is a change worth writing: it is what a factory reset
     * leaves behind, and leaving the old marks in flash would restore them on
     * the next boot. */
    _dirty = true;
    /* clear() means "as if freshly booted", and a fresh boot has never
     * written. Leaving the old timestamp here would make the first mark after
     * a reset wait out an interval it did not live through. */
    _last_persist_us = 0;
}

size_t ReplayWindow::tracked() const {
    size_t n = 0;
    for (const auto& p : _peers) {
        if (p.used) {
            n++;
        }
    }
    return n;
}

uint64_t ReplayWindow::lastCounter(uint32_t dev_id) const {
    for (const auto& p : _peers) {
        if (p.used && p.dev_id == dev_id) {
            return p.last_counter;
        }
    }
    return 0;
}

bool ReplayWindow::isTracked(uint32_t dev_id) const {
    for (const auto& p : _peers) {
        if (p.used && p.dev_id == dev_id) {
            return true;
        }
    }
    return false;
}

/* ─── Surviving a reboot ─────────────────────────────────────────────────── */

bool ReplayWindow::shouldPersist(int64_t now_us) const {
    if (!_dirty) {
        return false;
    }
    /* First write after a boot goes as soon as anything changes: the interval
     * measures from the last write, and there has not been one yet. */
    if (_last_persist_us == 0) {
        return true;
    }
    return (now_us - _last_persist_us) >= PERSIST_INTERVAL_US;
}

void ReplayWindow::markPersisted(int64_t now_us) {
    _dirty           = false;
    _last_persist_us = now_us;
}

size_t ReplayWindow::serialise(uint8_t* out, size_t max) const {
    if (out == nullptr || max < BLOB_BYTES) {
        return 0;
    }

    /*
     * Big-endian by hand rather than memcpy of the struct. The struct has
     * padding, an eviction tick that means nothing after a reboot, and a
     * layout the compiler is free to change; a blob written by one build and
     * read by another has to agree on every byte.
     */
    size_t n              = 0;
    out[n++]              = BLOB_VERSION;
    const size_t count_at = n++; /* filled in once the peers are counted */

    uint8_t written = 0;
    for (const auto& p : _peers) {
        if (!p.used) {
            continue;
        }
        out[n++] = static_cast<uint8_t>((p.dev_id >> 24) & 0xFF);
        out[n++] = static_cast<uint8_t>((p.dev_id >> 16) & 0xFF);
        out[n++] = static_cast<uint8_t>((p.dev_id >> 8) & 0xFF);
        out[n++] = static_cast<uint8_t>((p.dev_id) & 0xFF);
        for (int i = 0; i < 8; i++) {
            out[n++] = static_cast<uint8_t>((p.last_counter >> (56 - 8 * i)) & 0xFF);
        }
        written++;
    }
    out[count_at] = written;

    /* Zero the tail so a shorter table does not leave a previous, longer one
     * legible in the flash page behind it. */
    while (n < BLOB_BYTES) {
        out[n++] = 0;
    }
    return BLOB_BYTES;
}

bool ReplayWindow::deserialise(const uint8_t* in, size_t len) {
    if (in == nullptr || len < 2) {
        return false;
    }
    if (in[0] != BLOB_VERSION) {
        return false;
    }
    const uint8_t count = in[1];
    if (count > MAX_PEERS) {
        return false;
    }
    if (len < 2 + static_cast<size_t>(count) * PEER_BYTES) {
        return false;
    }

    /* Only touch the table once the whole blob has been checked. A partial
     * load is worse than none: marks that are wrong can lock a device out of
     * its own network until somebody notices. */
    clear();

    size_t n = 2;
    for (uint8_t i = 0; i < count; i++) {
        uint32_t dev_id = 0;
        for (int b = 0; b < 4; b++) {
            dev_id = (dev_id << 8) | in[n++];
        }
        uint64_t counter = 0;
        for (int b = 0; b < 8; b++) {
            counter = (counter << 8) | in[n++];
        }
        _peers[i].used         = true;
        _peers[i].dev_id       = dev_id;
        _peers[i].last_counter = counter;
        /*
         * Eviction order does not survive, and should not pretend to. Restored
         * peers all start level; whoever speaks first after the reboot earns
         * its place, which is the same rule that applied before it.
         */
        _peers[i].last_seen_at = 0;
    }

    /* A freshly restored table matches what is in flash by definition. */
    _dirty = false;
    return true;
}
