/*
 * =============================================================================
 * FILE:        pairing.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — device discovery and pairing.
 *
 * =============================================================================
 */

#include "pairing.h"

#include <cstdio>
#include <cstring>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"

#include "device_identity.h"
#include "room_directory.h"

static const char* TAG = "pairing";

/* ═══════════════════════════════════════════════════════════════════════════
 * Device side
 * ═══════════════════════════════════════════════════════════════════════════ */

PairingAgent& PairingAgent::instance() {
    static PairingAgent inst;
    return inst;
}

esp_err_t PairingAgent::begin() {
    if (_ready) {
        return ESP_OK;
    }

    /*
     * A fresh nonce every boot. Reusing one across reboots would let a stale
     * PAIR_DEVICE broadcast - still in flight, or replayed - reassign a device
     * that has since been paired to something else.
     *
     * Zero is reserved as "no nonce", so retry until it is not.
     */
    do {
        _nonce = esp_random();
    } while (_nonce == 0);

    _last_announce_us = 0; /* announce immediately on the first update() */
    _ready            = true;

    if (isSeeking()) {
        ESP_LOGI(TAG, "unpaired - announcing as %s, nonce 0x%08X",
                 deviceTypeName(DeviceIdentity::instance().type()), static_cast<unsigned>(_nonce));
    }
    return ESP_OK;
}

bool PairingAgent::isSeeking() const {
    return _ready && !DeviceIdentity::instance().isPaired();
}

void PairingAgent::update() {
    if (!isSeeking()) {
        return;
    }

    const int64_t now = esp_timer_get_time();
    const int64_t due = static_cast<int64_t>(PAIRING_ANNOUNCE_INTERVAL_MS) * 1000;
    if (_last_announce_us != 0 && (now - _last_announce_us) < due) {
        return;
    }
    _last_announce_us = now;

    DeviceIdentity& me = DeviceIdentity::instance();
    AnnouncementPacket pkt;
    protoBuildAnnouncement(pkt, me.uid(), me.type(), me.supportedTransports(), me.fwVersion(),
                           me.hwRevision(), STATE_PAIRING,
                           /*capabilities=*/0, me.roomUid(), _nonce);

    /*
     * Sent through Protocol so it goes out on every ready transport and picks
     * up the plaintext-announcement exemption when a network key is present.
     */
    Protocol::instance().sendAnnouncementFrame(pkt);
    ESP_LOGD(TAG, "announced (nonce 0x%08X)", static_cast<unsigned>(_nonce));
}

AckStatus PairingAgent::handlePairCommand(uint16_t src_uid, const uint8_t* params, uint8_t len) {
    uint16_t uid      = UID_BROADCAST;
    uint16_t room_uid = UID_NONE;
    uint32_t nonce    = 0;

    if (!pairDecodeParams(params, len, &uid, &room_uid, &nonce)) {
        ESP_LOGW(TAG, "PAIR_DEVICE with %u params, expected %u", len,
                 static_cast<unsigned>(PAIR_PARAM_LEN));
        return AckStatus::BAD_PARAMS;
    }

    /*
     * The nonce check is the whole reason pairing works on a shared medium.
     * Every unpaired device in range receives this broadcast; only the one it
     * was meant for may act on it.
     */
    if (nonce != _nonce) {
        ESP_LOGD(TAG, "PAIR_DEVICE for nonce 0x%08X, not mine - ignoring",
                 static_cast<unsigned>(nonce));
        return AckStatus::UNAUTHORISED;
    }

    if (!uidIsAssignable(uid)) {
        ESP_LOGE(TAG, "controller offered reserved uid 0x%04X", uid);
        return AckStatus::BAD_PARAMS;
    }

    DeviceIdentity& me = DeviceIdentity::instance();
    if (me.setUid(uid) != ESP_OK) {
        return AckStatus::FAIL;
    }
    me.setRoomUid(room_uid);

    /*
     * Remember who paired us. Without this a device with no room has no
     * heartbeat destination and falls back to broadcast, which every node in
     * range then has to receive and discard.
     */
    if (uidIsController(src_uid)) {
        me.setMainUid(src_uid);
    }

    ESP_LOGI(TAG, "paired: uid=0x%04X room=0x%04X main=0x%04X", uid, room_uid, me.mainUid());
    return AckStatus::OK;
}

esp_err_t PairingAgent::unpair() {
    const esp_err_t err = DeviceIdentity::instance().factoryReset();
    if (err != ESP_OK) {
        return err;
    }
    /* New identity, new nonce - see the note in begin(). */
    do {
        _nonce = esp_random();
    } while (_nonce == 0);
    _last_announce_us = 0;
    ESP_LOGW(TAG, "unpaired - announcing again with nonce 0x%08X", static_cast<unsigned>(_nonce));
    return ESP_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Controller side
 * ═══════════════════════════════════════════════════════════════════════════ */

PairingManager& PairingManager::instance() {
    static PairingManager inst;
    return inst;
}

esp_err_t PairingManager::begin() {
    _ready = true;
    ESP_LOGI(TAG, "pairing manager up (queue of %u)",
             static_cast<unsigned>(MAX_PAIRING_CANDIDATES));
    return ESP_OK;
}

PairCandidate* PairingManager::findMutable(uint32_t nonce) {
    if (nonce == 0) {
        return nullptr;
    }
    for (auto& c : _candidates) {
        if (c.used && c.nonce == nonce) {
            return &c;
        }
    }
    return nullptr;
}

const PairCandidate* PairingManager::find(uint32_t nonce) const {
    return const_cast<PairingManager*>(this)->findMutable(nonce);
}

PairCandidate* PairingManager::freeSlot() {
    for (auto& c : _candidates) {
        if (!c.used) {
            return &c;
        }
    }
    return nullptr;
}

void PairingManager::onAnnouncement(const AnnouncementPacket& pkt, Transport via,
                                    const uint8_t* link_addr) {
    if (!_ready) {
        return;
    }

    /* A device that already has a UID is the directory's business, not ours. */
    if (uidIsAssignable(pkt.uid)) {
        DeviceDirectory::instance().applyAnnouncement(pkt);
        return;
    }

    if (pkt.pair_nonce == 0) {
        /* An older or malformed announcement with no nonce cannot be paired
         * unambiguously, so refuse rather than risk assigning a duplicate. */
        ESP_LOGW(TAG, "ignoring %s announcement with no pairing nonce",
                 deviceTypeName(static_cast<DeviceType>(pkt.device_type)));
        return;
    }

    const int64_t now = esp_timer_get_time();
    PairCandidate* c  = findMutable(pkt.pair_nonce);
    const bool is_new = (c == nullptr);

    if (is_new) {
        c = freeSlot();
        if (c == nullptr) {
            /* Queue full. Dropping the newest is the kinder failure: the
             * candidates already queued are the ones the user is looking at. */
            ESP_LOGW(TAG, "pairing queue full (%u), ignoring new device",
                     static_cast<unsigned>(MAX_PAIRING_CANDIDATES));
            return;
        }
        *c               = PairCandidate{};
        c->nonce         = pkt.pair_nonce;
        c->first_seen_us = now;
        c->used          = true;
        _count++;
    }

    c->type                 = static_cast<DeviceType>(pkt.device_type);
    c->supported_transports = pkt.supported_transports;
    c->fw_version           = pkt.fw_version;
    c->hw_revision          = pkt.hw_revision;
    c->heard_on             = via;
    c->last_seen_us         = now;
    if (link_addr != nullptr) {
        std::memcpy(c->link_addr, link_addr, PROTO_LINK_ADDR_LEN);
        c->link_addr_valid = true;
    }

    if (is_new) {
        ESP_LOGI(TAG, "new %s available to pair (nonce 0x%08X, via %s)", deviceTypeName(c->type),
                 static_cast<unsigned>(c->nonce), transportName(via));
        if (_on_candidate) {
            _on_candidate(*c);
        }
    }
}

esp_err_t PairingManager::accept(uint32_t nonce, uint16_t room_uid, const char* name,
                                 uint16_t uid) {
    PairCandidate* c = findMutable(nonce);
    if (c == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }

    DeviceDirectory& dir = DeviceDirectory::instance();

    /* Refuse before touching the radio if the room cannot take another
     * device - a half-completed pairing is worse than a clean refusal. */
    if (room_uid != UID_NONE && !RoomDirectory::instance().hasSpace(room_uid)) {
        ESP_LOGW(TAG, "room 0x%04X is full", room_uid);
        return ESP_ERR_INVALID_STATE;
    }

    uint16_t assigned = uid;
    if (!uidIsAssignable(assigned)) {
        assigned = dir.allocateUid();
        if (!uidIsAssignable(assigned)) {
            return ESP_ERR_NO_MEM;
        }
    } else if (dir.contains(assigned)) {
        ESP_LOGE(TAG, "uid 0x%04X already in use", assigned);
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t params[PAIR_PARAM_LEN];
    pairEncodeParams(params, assigned, room_uid, nonce);

    /*
     * Broadcast: the device has no UID yet, so there is nothing to unicast to.
     * The nonce in the payload is what stops every other unpaired device in
     * range from taking this UID too.
     *
     * Broadcasts are not ACKed by design (a WAKE_POLL answered by twenty
     * devices at once is a storm), so success is confirmed the other way
     * round: the device's next announcement carries the UID we just gave it.
     */
    const esp_err_t tx = Protocol::instance().broadcast(
            c->type, static_cast<uint8_t>(FnCommon::PAIR_DEVICE), params, sizeof(params));
    if (tx != ESP_OK) {
        ESP_LOGE(TAG, "could not transmit PAIR_DEVICE: %s", esp_err_to_name(tx));
        return tx;
    }

    /*
     * Record it now rather than waiting for confirmation. The device stores
     * its UID before replying, so if the confirmation is lost we would
     * otherwise have a device using a UID the controller does not know about -
     * a far worse state than a directory entry that turns out to be offline.
     */
    const esp_err_t added = dir.add(assigned, c->type, name, room_uid);
    if (added != ESP_OK) {
        ESP_LOGE(TAG, "directory rejected 0x%04X: %s", assigned, esp_err_to_name(added));
        return added;
    }

    /* Seed what we already know, so the first command does not have to
     * rediscover the transport or wait for an announcement. */
    dir.peerSeen(assigned, c->heard_on, c->link_addr_valid ? c->link_addr : nullptr);

    ESP_LOGI(TAG, "assigned uid 0x%04X to %s (nonce 0x%08X)", assigned, deviceTypeName(c->type),
             static_cast<unsigned>(nonce));

    const uint32_t done_nonce = c->nonce;
    *c                        = PairCandidate{};
    _count--;

    if (_on_result) {
        _on_result(done_nonce, assigned, true);
    }
    return ESP_OK;
}

esp_err_t PairingManager::reject(uint32_t nonce) {
    PairCandidate* c = findMutable(nonce);
    if (c == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "rejected %s (nonce 0x%08X)", deviceTypeName(c->type),
             static_cast<unsigned>(nonce));
    *c = PairCandidate{};
    _count--;
    if (_on_result) {
        _on_result(nonce, UID_BROADCAST, false);
    }
    return ESP_OK;
}

uint8_t PairingManager::sweepExpired() {
    const int64_t now = esp_timer_get_time();
    const int64_t ttl = static_cast<int64_t>(PAIRING_CANDIDATE_TTL_MS) * 1000;
    uint8_t dropped   = 0;

    for (auto& c : _candidates) {
        if (c.used && (now - c.last_seen_us) > ttl) {
            ESP_LOGD(TAG, "candidate 0x%08X expired", static_cast<unsigned>(c.nonce));
            const uint32_t nonce = c.nonce;
            c                    = PairCandidate{};
            _count--;
            dropped++;
            if (_on_result) {
                _on_result(nonce, UID_BROADCAST, false);
            }
        }
    }
    return dropped;
}

void PairingManager::forEach(const std::function<bool(const PairCandidate&)>& fn) const {
    if (!fn) {
        return;
    }
    for (const auto& c : _candidates) {
        if (c.used && !fn(c)) {
            return;
        }
    }
}

void PairingManager::clear() {
    for (auto& c : _candidates) {
        c = PairCandidate{};
    }
    _count = 0;
}
