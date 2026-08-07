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
    return true;
}

void ReplayWindow::clear() {
    for (auto& p : _peers) {
        p = Peer{};
    }
    _tick      = 0;
    _evictions = 0;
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
