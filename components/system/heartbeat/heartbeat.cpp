/*
 * =============================================================================
 * FILE:        heartbeat.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — periodic status with device-side duplicate suppression.
 *
 * =============================================================================
 */

#include "heartbeat.h"

#include <cstring>

#include "esp_log.h"
#include "esp_timer.h"

#include "device_identity.h"

static const char* TAG = "heartbeat";

/* ─── CRC32 ──────────────────────────────────────────────────────────────── */

uint32_t hbCrc32(const uint8_t* data, uint8_t len) {
    /*
     * Bitwise rather than table-driven. A 256-entry table costs 1 KB of flash
     * to save microseconds on a payload of at most 10 bytes, computed once
     * every two minutes. Not a trade worth making.
     */
    uint32_t crc = 0xFFFFFFFFu;
    if (data == nullptr) {
        return ~crc;
    }
    for (uint8_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; bit++) {
            const uint32_t mask = -(crc & 1u);
            crc                 = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Device side
 * ═══════════════════════════════════════════════════════════════════════════ */

HeartbeatSender& HeartbeatSender::instance() {
    static HeartbeatSender inst;
    return inst;
}

esp_err_t HeartbeatSender::begin() {
    _last_sent_us = 0; /* first update() reports immediately */
    _last_hash    = 0;
    _identical    = 0;
    _suppressed   = false;
    _forced       = true; /* prove liveness as soon as we are able */
    _sent         = 0;
    _ready        = true;

    ESP_LOGI(TAG, "heartbeat every %u s, quiet after %u identical",
             static_cast<unsigned>(HEARTBEAT_INTERVAL_MS / 1000),
             static_cast<unsigned>(HEARTBEAT_SUPPRESS_AFTER));
    return ESP_OK;
}

uint16_t HeartbeatSender::destination() const {
    const DeviceIdentity& me = DeviceIdentity::instance();

    /*
     * Prefer the room controller: it is nearer, it is the node that acts on
     * the reading, and it keeps traffic off the main controller. Fall back to
     * the main controller, then to broadcast for a device that has been paired
     * but has not yet been told who owns it.
     */
    if (uidIsAssignable(me.roomUid())) {
        return me.roomUid();
    }
    if (uidIsAssignable(me.mainUid())) {
        return me.mainUid();
    }
    return UID_BROADCAST;
}

bool HeartbeatSender::sendBeat(const uint8_t* status, uint8_t len, bool final_before_quiet) {
    uint8_t flags = STATE_ONLINE;
    if (final_before_quiet) {
        /*
         * The whole point of this flag. Without it the controller cannot tell
         * a device that has deliberately gone quiet from one that has died,
         * and DeviceDirectory::sweepStale() would mark a perfectly healthy
         * sensor offline for doing exactly what it was designed to do.
         */
        flags |= STATE_SUPPRESSED;
    }

    const esp_err_t rc = Protocol::instance().sendHeartbeat(destination(), flags, status, len);
    if (rc != ESP_OK) {
        ESP_LOGD(TAG, "heartbeat not sent: %s", esp_err_to_name(rc));
        return false;
    }

    _last_sent_us = esp_timer_get_time();
    _sent++;
    return true;
}

bool HeartbeatSender::update() {
    if (!_ready || !_provider) {
        return false;
    }

    /* An unpaired device is announcing itself, not reporting status. */
    if (!DeviceIdentity::instance().isPaired()) {
        return false;
    }

    uint8_t status[PROTO_PARAM_MAX] = {0};
    const uint8_t len               = _provider(status, PROTO_PARAM_MAX);
    const uint32_t hash             = hbCrc32(status, len);

    /*
     * A changed status always resumes reporting, whatever the schedule or the
     * suppression state says. This is what makes device-side suppression safe:
     * the device cannot go quiet through a change, because it is the thing
     * that notices the change.
     */
    if (hash != _last_hash) {
        const bool was_quiet = _suppressed;
        _last_hash           = hash;
        _identical           = 0;
        _suppressed          = false;
        /*
         * Consume the forced flag here too. It is set by begin(),
         * notifyChanged() and onWakePoll(), and a status change satisfies all
         * three. Leaving it set meant the *next* call also sent, which pushed
         * an extra beat out and made the suppression count one short.
         */
        _forced = false;
        if (was_quiet) {
            ESP_LOGI(TAG, "status changed - resuming heartbeat");
        }
        return sendBeat(status, len, false);
    }

    if (_forced) {
        _forced = false;
        return sendBeat(status, len, false);
    }

    if (_suppressed) {
        return false; /* nothing new to say */
    }

    const int64_t now = esp_timer_get_time();
    const int64_t due = static_cast<int64_t>(HEARTBEAT_INTERVAL_MS) * 1000;
    if (_last_sent_us != 0 && (now - _last_sent_us) < due) {
        return false;
    }

    /*
     * Identical again. Count it, and once we hit the threshold send one last
     * beat flagged SUPPRESSED before going quiet.
     */
    if (_identical < 0xFF) {
        _identical++;
    }

    const bool going_quiet = (_identical >= HEARTBEAT_SUPPRESS_AFTER);
    const bool sent        = sendBeat(status, len, going_quiet);

    if (sent && going_quiet) {
        _suppressed = true;
        ESP_LOGI(TAG, "status unchanged for %u beats - going quiet",
                 static_cast<unsigned>(_identical));
    }
    return sent;
}

void HeartbeatSender::notifyChanged() {
    /* Clearing the hash guarantees the next update() sees a difference, even
     * if the caller was wrong and nothing actually changed. */
    _last_hash  = 0;
    _identical  = 0;
    _suppressed = false;
    _forced     = true;
}

void HeartbeatSender::onWakePoll() {
    ESP_LOGD(TAG, "wake poll - reporting");
    _suppressed = false;
    _identical  = 0;
    _forced     = true;
}

void HeartbeatSender::onSuppressCommand() {
    ESP_LOGI(TAG, "controller asked for quiet");
    _suppressed = true;
    _forced     = false;
}

void HeartbeatSender::onResumeCommand() {
    ESP_LOGI(TAG, "controller asked for reporting");
    _suppressed = false;
    _identical  = 0;
    _forced     = true;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Controller side
 * ═══════════════════════════════════════════════════════════════════════════ */

HeartbeatMonitor& HeartbeatMonitor::instance() {
    static HeartbeatMonitor inst;
    return inst;
}

esp_err_t HeartbeatMonitor::begin() {
    _received = 0;
    _ready    = true;
    return ESP_OK;
}

void HeartbeatMonitor::onHeartbeat(const HeartbeatPacket& pkt, Transport via) {
    if (!_ready) {
        return;
    }
    _received++;

    DeviceDirectory& dir = DeviceDirectory::instance();

    /*
     * peerSeen() first: it refreshes last-seen and learns the transport. Then
     * applyHeartbeat() folds in the reported flags, which is also where the
     * device's own STATE_SUPPRESSED reaches the directory - that is what stops
     * sweepStale() marking a deliberately quiet device offline.
     */
    dir.peerSeen(pkt.src_uid, via, nullptr);
    dir.applyHeartbeat(pkt.src_uid, pkt.status_flags);

    const bool wants_quiet = (pkt.status_flags & STATE_SUPPRESSED) != 0;
    dir.setSuppressed(pkt.src_uid, wants_quiet);
    if (wants_quiet) {
        ESP_LOGD(TAG, "0x%04X going quiet - expected silence from here", pkt.src_uid);
    }

    if (_observer) {
        _observer(pkt.src_uid, static_cast<DeviceType>(pkt.device_type), pkt.status_data,
                  pkt.status_len);
    }
}

esp_err_t HeartbeatMonitor::pollAll() {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    /*
     * Broadcast, and deliberately not ACKed - the protocol never ACKs a
     * broadcast, which is exactly right here: twenty devices answering in the
     * same millisecond is the storm this avoids. The replies arrive as
     * heartbeats, spread over however long each device takes to notice.
     */
    const esp_err_t rc = Protocol::instance().broadcast(DeviceType::MAIN_CONTROLLER,
                                                        static_cast<uint8_t>(FnCommon::WAKE_POLL));

    if (rc == ESP_OK) {
        /* Everything is about to report, so nothing is quiet any more. */
        DeviceDirectory::instance().forEach([](const DeviceEntry& e) {
            DeviceDirectory::instance().setSuppressed(e.uid, false);
            return true;
        });
        ESP_LOGI(TAG, "wake poll broadcast");
    }
    return rc;
}

esp_err_t HeartbeatMonitor::suppress(uint16_t uid) {
    const esp_err_t rc = Protocol::instance().send(uid, DeviceType::UNKNOWN,
                                                   static_cast<uint8_t>(FnCommon::SUPPRESS_BEAT));
    if (rc == ESP_OK) {
        DeviceDirectory::instance().setSuppressed(uid, true);
    }
    return rc;
}

esp_err_t HeartbeatMonitor::resume(uint16_t uid) {
    const esp_err_t rc = Protocol::instance().send(uid, DeviceType::UNKNOWN,
                                                   static_cast<uint8_t>(FnCommon::RESUME_BEAT));
    if (rc == ESP_OK) {
        DeviceDirectory::instance().setSuppressed(uid, false);
    }
    return rc;
}

uint16_t HeartbeatMonitor::suppressedCount() const {
    uint16_t n = 0;
    DeviceDirectory::instance().forEach([&n](const DeviceEntry& e) {
        if (e.isSuppressed()) {
            n++;
        }
        return true;
    });
    return n;
}
