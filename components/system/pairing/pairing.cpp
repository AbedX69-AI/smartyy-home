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

#include "config_store.h"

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

    ConfigStore& cfg = ConfigStore::instance();
    cfg.getString(PAIRING_INSTALL_CODE_KEY, _install_code, sizeof(_install_code), "");
    if (_install_code[0] == '\0') {
        if (!cfg.exists(PAIRING_INSTALL_CODE_KEY)) {
            ESP_LOGW(TAG,
                     "no install code - announcements carry no proof, so a "
                     "controller that requires one will not offer to pair this device");
        } else {
            /* Same distinction as the controller: a storage fault here means a
             * provisioned device silently stops being pairable anywhere. */
            ESP_LOGE(TAG,
                     "install code key exists but could not be read - announcements "
                     "will carry no proof");
        }
    }

    if (isSeeking()) {
        ESP_LOGI(TAG, "unpaired - announcing as %s, nonce 0x%08X",
                 deviceTypeName(DeviceIdentity::instance().type()), static_cast<unsigned>(_nonce));
    }
    return ESP_OK;
}

esp_err_t PairingAgent::setInstallCode(const char* code) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    if (code == nullptr || code[0] == '\0') {
        _install_code[0] = '\0';
        ConfigStore::instance().eraseKey(PAIRING_INSTALL_CODE_KEY);
        ConfigStore::instance().commit();
        ESP_LOGW(TAG, "install code cleared");
        return ESP_OK;
    }

    if (!installCodeIsValid(code)) {
        /* Deliberately does not log the code, or its length. */
        ESP_LOGE(TAG, "install code rejected: must be %d-%d characters", INSTALL_CODE_MIN,
                 INSTALL_CODE_MAX);
        return ESP_ERR_INVALID_ARG;
    }

    std::strncpy(_install_code, code, sizeof(_install_code) - 1);
    _install_code[sizeof(_install_code) - 1] = '\0';

    const esp_err_t err =
            ConfigStore::instance().setString(PAIRING_INSTALL_CODE_KEY, _install_code);
    ConfigStore::instance().commit();
    ESP_LOGI(TAG, "install code set");
    return err;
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

    /*
     * The proof is recomputed for every announcement rather than cached. It is
     * one HMAC every three seconds while unpaired and never again afterwards,
     * which is not worth holding derived key material in RAM for.
     */
    uint8_t proof[PAIR_PROOF_LEN];
    const bool have_code = (_install_code[0] != '\0');
    if (have_code) {
        pairComputeProof(_install_code, _nonce, static_cast<uint8_t>(me.type()), me.fwVersion(),
                         me.hwRevision(), proof);
    }

    AnnouncementPacket pkt;
    protoBuildAnnouncement(pkt, me.uid(), me.type(), me.supportedTransports(), me.fwVersion(),
                           me.hwRevision(), STATE_PAIRING,
                           /*capabilities=*/0, me.roomUid(), _nonce, have_code ? proof : nullptr);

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

    /*
     * A failed read falls back to no code, which means falling back to
     * unauthenticated pairing. That is the right behaviour — refusing to pair
     * at all would leave a house with a flaky NVS unable to replace a bulb —
     * but it must not look the same in the log as never having set one. An
     * operator needs to be able to tell "I have not configured this yet" from
     * "my security control just turned itself off".
     */
    ConfigStore& cfg = ConfigStore::instance();
    cfg.getString(PAIRING_INSTALL_CODE_KEY, _install_code, sizeof(_install_code), "");
    if (_install_code[0] != '\0') {
        ESP_LOGI(TAG, "install code set - announcements without a valid proof are dropped");
    } else if (!cfg.exists(PAIRING_INSTALL_CODE_KEY)) {
        ESP_LOGW(TAG,
                 "no install code set - pairing is confirmed but NOT authenticated; "
                 "anything in range during the window can be offered to the user");
    } else {
        /* The key is there but did not come back. That is a storage fault, and
         * it has just silently disabled the check — which must not read the
         * same way in a log as never having configured one. */
        ESP_LOGE(TAG,
                 "install code key exists but could not be read - pairing has FALLEN BACK "
                 "to unauthenticated. This is a storage fault, not a missing setting.");
    }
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

esp_err_t PairingManager::setInstallCode(const char* code) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    if (code == nullptr || code[0] == '\0') {
        _install_code[0] = '\0';
        ConfigStore::instance().eraseKey(PAIRING_INSTALL_CODE_KEY);
        ConfigStore::instance().commit();
        ESP_LOGW(TAG, "install code cleared - pairing is no longer authenticated");
        return ESP_OK;
    }

    if (!installCodeIsValid(code)) {
        ESP_LOGE(TAG, "install code rejected: must be %d-%d characters", INSTALL_CODE_MIN,
                 INSTALL_CODE_MAX);
        return ESP_ERR_INVALID_ARG;
    }

    std::strncpy(_install_code, code, sizeof(_install_code) - 1);
    _install_code[sizeof(_install_code) - 1] = '\0';

    const esp_err_t err =
            ConfigStore::instance().setString(PAIRING_INSTALL_CODE_KEY, _install_code);
    ConfigStore::instance().commit();
    ESP_LOGI(TAG, "install code set");
    return err;
}

bool PairingManager::rejectedProofRecently() const {
    if (_last_proof_reject_us == 0) {
        return false;
    }
    const int64_t age = esp_timer_get_time() - _last_proof_reject_us;
    return age < static_cast<int64_t>(PAIRING_CANDIDATE_TTL_MS) * 1000;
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

    /*
     * Install-code gate.
     *
     * Dropped here, before a candidate exists, so a device that cannot prove
     * it belongs to this house is never shown to the user at all. Surfacing it
     * as "unverified" and letting them decide sounds friendlier and is worse:
     * the entire attack is that someone installing a light taps yes on the
     * light-shaped thing that just appeared.
     */
    bool authenticated = false;
    if (_install_code[0] != '\0') {
        uint8_t expected[PAIR_PROOF_LEN];
        pairComputeProof(_install_code, pkt.pair_nonce, pkt.device_type, pkt.fw_version,
                         pkt.hw_revision, expected);

        /*
         * The flag is not the security boundary — the tag comparison is. An
         * announcement with no proof carries four zero bytes, which fail the
         * comparison anyway, so removing the flag check here would not let
         * anything through.
         *
         * It is kept for two smaller reasons: it separates "did not try" from
         * "tried and got it wrong" in the log below, which are different
         * problems to chase; and it covers the one-in-four-billion case where
         * a legitimate tag really is all zeroes. Do not "simplify" it away
         * expecting a test to object — none will.
         */
        const bool has_proof = (pkt.state_flags & STATE_HAS_PROOF) != 0;
        if (!has_proof || !pairProofMatches(pkt.reserved, expected)) {
            _rejected_for_proof++;
            _last_proof_reject_us = esp_timer_get_time();
            /* Logged at warning because it is either an attack or a device
             * provisioned with the wrong code, and both need looking at. The
             * nonce is safe to print; it is not a secret. */
            ESP_LOGW(TAG, "dropped %s announcement (nonce 0x%08X): %s",
                     deviceTypeName(static_cast<DeviceType>(pkt.device_type)),
                     static_cast<unsigned>(pkt.pair_nonce),
                     has_proof ? "install code does not match" : "no install code proof");
            return;
        }
        authenticated = true;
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
    c->authenticated        = authenticated;
    if (link_addr != nullptr) {
        std::memcpy(c->link_addr, link_addr, PROTO_LINK_ADDR_LEN);
        c->link_addr_valid = true;
    }

    if (is_new) {
        ESP_LOGI(TAG, "new %s available to pair (nonce 0x%08X, via %s, %s)",
                 deviceTypeName(c->type), static_cast<unsigned>(c->nonce), transportName(via),
                 c->authenticated ? "install code verified" : "UNVERIFIED");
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
