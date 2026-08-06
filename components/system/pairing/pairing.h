/*
 * =============================================================================
 * FILE:        pairing.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x) + host unit tests
 * =============================================================================
 *
 * Protocol v2 — device discovery and pairing.
 *
 * Two halves that never both run on the same node:
 *
 *   PairingAgent    on a leaf device. Announces itself until a controller
 *                   assigns it a UID, then goes quiet.
 *   PairingManager  on a controller. Collects announcements into a queue for
 *                   the user to confirm, then assigns UIDs.
 *
 * =============================================================================
 * THE FLOW
 * =============================================================================
 *
 *   device                          controller                    user
 *   ------                          ----------                    ----
 *   power on, uid = 0x0000
 *   announce (nonce=0x8F3A…) ──────► queue candidate
 *        │  every 3s                     │
 *        │                               └──── "New LIGHT found" ────►
 *        │                                                            │
 *        │                          ◄──── accept, room = Kitchen ─────┘
 *        │                               allocate uid 0x0142
 *   ◄──── PAIR_DEVICE ──────────────────  broadcast
 *         [uid][room][nonce]
 *   nonce matches mine
 *   store uid, room ──── ACK ──────►      add to directory
 *   stop announcing                       candidate removed
 *   start heartbeat
 *
 * =============================================================================
 * WHY PAIR_DEVICE IS BROADCAST, AND WHY IT CARRIES A NONCE
 * =============================================================================
 *
 * An unpaired device has no UID, so there is nothing to unicast to. Some
 * transports (LoRa) do not expose a link address to reply to either. The
 * assignment therefore has to go out as a broadcast.
 *
 * Broadcast alone is not enough: two unpaired lights in range would both take
 * the same UID and the network would have a duplicate before it even started.
 * Each device generates a random nonce at boot and puts it in its
 * announcements; the controller echoes that nonce back in PAIR_DEVICE, and a
 * device ignores any pairing command carrying someone else's nonce.
 *
 * =============================================================================
 * USAGE — leaf device
 * =============================================================================
 *
 *     PairingAgent& agent = PairingAgent::instance();
 *     agent.begin();
 *
 *     // in the main loop, or from a timer:
 *     agent.update();
 *
 * =============================================================================
 * USAGE — controller
 * =============================================================================
 *
 *     PairingManager& pm = PairingManager::instance();
 *     pm.begin();
 *     pm.setCandidateCallback([](const PairCandidate& c) {
 *         ui_show_new_device(deviceTypeName(c.type), c.nonce);
 *     });
 *
 *     // when the user taps "Yes, it's in the Kitchen":
 *     pm.accept(c.nonce, kitchen_room_uid, "Kitchen Light");
 *
 * =============================================================================
 */

#ifndef PAIRING_H
#define PAIRING_H

#include <cstdint>
#include <functional>

#include "esp_err.h"

#include "device_directory.h"
#include "install_code.h"
#include "protocol.h"
#include "protocol_packet.h"
#include "protocol_types.h"
#include "registry_limits.h"

/**
 * ConfigStore key holding this node's install code.
 *
 * Same key on both sides: a controller stores the house code the installer
 * typed in, a device stores the one it was provisioned with. There is no
 * default — see install_code.h for why shipping one would be worse than
 * shipping none.
 */
#define PAIRING_INSTALL_CODE_KEY "install_code"

/* ─── Tunables ───────────────────────────────────────────────────────────── */

/** How often an unpaired device re-announces itself. */
#define PAIRING_ANNOUNCE_INTERVAL_MS 3000

/**
 * How long a controller keeps an unconfirmed candidate.
 *
 * The device re-announces every few seconds, so an expired candidate
 * reappears almost immediately — expiry exists to clear devices that have
 * been switched off or carried away, not to impose a deadline on the user.
 */
#define PAIRING_CANDIDATE_TTL_MS 120000 /* 2 minutes */

/* ─── Candidate ──────────────────────────────────────────────────────────── */

/** An unpaired device a controller has heard from. */
struct PairCandidate {
    uint32_t nonce                         = 0;  ///< Identifies this device; not secret
    DeviceType type                        = DeviceType::UNKNOWN;
    uint8_t supported_transports           = 0;
    uint16_t fw_version                    = 0;
    uint8_t hw_revision                    = 0;
    Transport heard_on                     = Transport::ESPNOW;
    uint8_t link_addr[PROTO_LINK_ADDR_LEN] = {0};
    bool link_addr_valid                   = false;
    int64_t first_seen_us                  = 0;
    int64_t last_seen_us                   = 0;
    bool used                              = false;

    /**
     * Did this device prove it knows the house install code?
     *
     * Always false when the controller has no code configured — absence of a
     * check is not evidence of anything, and a UI that showed "verified"
     * because nothing was verified would be worse than showing nothing.
     */
    bool authenticated = false;
};

/** Fired when a new candidate appears (not on every re-announcement). */
using PairCandidateFn = std::function<void(const PairCandidate& candidate)>;

/** Fired when a candidate is confirmed paired, or gives up. */
using PairResultFn = std::function<void(uint32_t nonce, uint16_t uid, bool ok)>;

/* ─── Device side ────────────────────────────────────────────────────────── */

/**
 * @brief Announces an unpaired device until a controller assigns it a UID.
 *
 * Does nothing once `DeviceIdentity::isPaired()` is true, so it is safe to
 * start unconditionally.
 */
class PairingAgent {
public:
    static PairingAgent& instance();

    PairingAgent(const PairingAgent&)            = delete;
    PairingAgent& operator=(const PairingAgent&) = delete;

    /**
     * @brief Generate this boot's pairing nonce and hook the protocol.
     *
     * Requires DeviceIdentity::begin() and Protocol::begin() to have run.
     */
    esp_err_t begin();

    /**
     * @brief Re-announce if it is time to. Cheap; call it often.
     *
     * Returns immediately once the device is paired.
     */
    void update();

    /** This boot's pairing nonce. Changes on every reboot. */
    uint32_t nonce() const { return _nonce; }

    /**
     * @brief Set the install code this device proves knowledge of, and store it.
     *
     * Normally written once at provisioning. Passing nullptr or an empty
     * string clears it, after which announcements carry no proof and only a
     * controller that has no code of its own will queue them.
     *
     * @retval ESP_OK                 Stored.
     * @retval ESP_ERR_INVALID_ARG    Fails installCodeIsValid().
     * @retval ESP_ERR_INVALID_STATE  begin() has not run.
     */
    esp_err_t setInstallCode(const char* code);

    /** True if this device has an install code to prove. */
    bool hasInstallCode() const { return _install_code[0] != '\0'; }

    /**
     * @brief Handle a PAIR_DEVICE command.
     *
     * Wire this into the device's command handler:
     *
     *     if (fn == static_cast<uint8_t>(FnCommon::PAIR_DEVICE)) {
     *         return PairingAgent::instance().handlePairCommand(src_uid, params, len);
     *     }
     *
     * @retval AckStatus::OK            UID accepted and stored.
     * @retval AckStatus::BAD_PARAMS    Wrong parameter length.
     * @retval AckStatus::UNAUTHORISED  Nonce is not ours — meant for another
     *                                  device that happened to be in range.
     * @retval AckStatus::FAIL          Storing the UID failed.
     *
     * @param src_uid  Who sent the assignment. Recorded as this device's main
     *                 controller so its heartbeats have somewhere to go before
     *                 it is placed in a room.
     */
    AckStatus handlePairCommand(uint16_t src_uid, const uint8_t* params, uint8_t len);

    /** True while this device is announcing itself and waiting to be paired. */
    bool isSeeking() const;

    /** @brief Forget the UID and start announcing again. */
    esp_err_t unpair();

private:
    PairingAgent() = default;

    uint32_t _nonce                          = 0;
    int64_t _last_announce_us                = 0;
    bool _ready                              = false;
    char _install_code[INSTALL_CODE_MAX + 1] = {0};
};

/* ─── Controller side ────────────────────────────────────────────────────── */

/**
 * @brief Collects unpaired devices and assigns them UIDs on user confirmation.
 */
class PairingManager {
public:
    static PairingManager& instance();

    PairingManager(const PairingManager&)            = delete;
    PairingManager& operator=(const PairingManager&) = delete;

    /**
     * @brief Start accepting announcements. Requires the directory to be up.
     *
     * Loads the house install code from ConfigStore. Logs a warning if there
     * is none, because in that state pairing is confirmed but not
     * authenticated — which is the behaviour this project shipped with, and
     * worth saying out loud rather than leaving to be discovered.
     */
    esp_err_t begin();

    /**
     * @brief Set the house install code, and store it.
     *
     * Once set, an announcement that does not carry a matching proof is
     * dropped: it never becomes a candidate and the user is never asked about
     * it. Passing nullptr or an empty string clears it and returns the
     * controller to unauthenticated pairing.
     *
     * @retval ESP_OK                 Stored.
     * @retval ESP_ERR_INVALID_ARG    Fails installCodeIsValid().
     * @retval ESP_ERR_INVALID_STATE  begin() has not run.
     */
    esp_err_t setInstallCode(const char* code);

    /** True if this controller will require a proof. */
    bool requiresProof() const { return _install_code[0] != '\0'; }

    /** How many announcements have been dropped for a bad or missing proof. */
    uint32_t rejectedForProof() const { return _rejected_for_proof; }

    /**
     * @brief Was something dropped for a bad proof recently enough to mention?
     *
     * Exists for the user interface, not for diagnostics. Without it, a device
     * provisioned with the wrong install code is indistinguishable from a
     * device that is unplugged: the pairing queue is empty either way, and the
     * user gets the same "nothing found" and spends an hour power-cycling a
     * light that works perfectly.
     *
     * Uses the candidate TTL as its window, so "recent" means the same span of
     * time that a good candidate would still be waiting in.
     */
    bool rejectedProofRecently() const;

    /**
     * @brief Feed in an announcement.
     *
     * Wire this into the protocol's announce handler. Announcements from
     * already-paired devices are ignored here — the directory handles those.
     */
    void onAnnouncement(const AnnouncementPacket& pkt, Transport via, const uint8_t* link_addr);

    /**
     * @brief Accept a candidate, assign it a UID, and add it to the directory.
     *
     * The UID is allocated automatically unless @p uid is given explicitly.
     *
     * @param nonce     Identifies the candidate.
     * @param room_uid  Room to assign, or UID_NONE.
     * @param name      Display name, or nullptr for a generated one.
     * @param uid       Specific UID to assign, or UID_BROADCAST to allocate.
     *
     * @retval ESP_OK                 Assignment sent and the device ACKed.
     * @retval ESP_ERR_NOT_FOUND      No candidate with that nonce.
     * @retval ESP_ERR_NO_MEM         Directory full, or no free UID.
     * @retval ESP_ERR_INVALID_STATE  Room is at MAX_DEVICES_PER_ROOM.
     * @retval ESP_ERR_TIMEOUT        Device never confirmed. The candidate is
     *                                kept so the user can retry.
     */
    esp_err_t accept(uint32_t nonce, uint16_t room_uid = UID_NONE, const char* name = nullptr,
                     uint16_t uid = UID_BROADCAST);

    /**
     * @brief Drop a candidate without pairing it.
     *
     * It will reappear on the device's next announcement — this is "not now",
     * not "never". Persistent ignoring is a UI concern.
     */
    esp_err_t reject(uint32_t nonce);

    /** @brief Drop candidates not heard from within PAIRING_CANDIDATE_TTL_MS. */
    uint8_t sweepExpired();

    /** @return The candidate with this nonce, or nullptr. */
    const PairCandidate* find(uint32_t nonce) const;

    /** Number of candidates waiting for a decision. */
    uint8_t pending() const { return _count; }

    /** @brief Visit each waiting candidate. Return false from @p fn to stop. */
    void forEach(const std::function<bool(const PairCandidate&)>& fn) const;

    /** @brief Forget every candidate. */
    void clear();

    void setCandidateCallback(PairCandidateFn fn) { _on_candidate = std::move(fn); }
    void setResultCallback(PairResultFn fn) { _on_result = std::move(fn); }

private:
    PairingManager() = default;

    PairCandidate* findMutable(uint32_t nonce);
    PairCandidate* freeSlot();

    PairCandidate _candidates[MAX_PAIRING_CANDIDATES];
    uint8_t _count                           = 0;
    bool _ready                              = false;
    char _install_code[INSTALL_CODE_MAX + 1] = {0};
    uint32_t _rejected_for_proof             = 0;
    int64_t _last_proof_reject_us            = 0;
    PairCandidateFn _on_candidate;
    PairResultFn _on_result;
};

/* ─── Shared payload helpers ─────────────────────────────────────────────── */

/** Bytes in a PAIR_DEVICE parameter block: uid(2) + room_uid(2) + nonce(4). */
#define PAIR_PARAM_LEN 8

/** @brief Encode PAIR_DEVICE parameters into @p out (>= PAIR_PARAM_LEN). */
static inline void pairEncodeParams(uint8_t* out, uint16_t uid, uint16_t room_uid, uint32_t nonce) {
    protoPutU16(out + 0, uid);
    protoPutU16(out + 2, room_uid);
    protoPutU32(out + 4, nonce);
}

/** @brief Decode PAIR_DEVICE parameters. @return false if @p len is wrong. */
static inline bool pairDecodeParams(const uint8_t* in, uint8_t len, uint16_t* uid,
                                    uint16_t* room_uid, uint32_t* nonce) {
    if (in == nullptr || len < PAIR_PARAM_LEN) {
        return false;
    }
    if (uid != nullptr) {
        *uid = protoGetU16(in + 0);
    }
    if (room_uid != nullptr) {
        *room_uid = protoGetU16(in + 2);
    }
    if (nonce != nullptr) {
        *nonce = protoGetU32(in + 4);
    }
    return true;
}

#endif /* PAIRING_H */
