/*
 * =============================================================================
 * FILE:        room_controller.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — standalone room controller: relaying and inventory.
 *
 * =============================================================================
 */

#include "room_controller.h"

#include <cstring>

#include "esp_log.h"
#include "esp_timer.h"

#include "device_identity.h"

static const char* TAG = "roomctrl";

/** Milliseconds since boot, wrapped into 32 bits. */
static inline uint32_t nowMs() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

RoomControllerAgent& RoomControllerAgent::instance() {
    static RoomControllerAgent inst;
    return inst;
}

esp_err_t RoomControllerAgent::begin(uint16_t room_uid) {
    if (room_uid == UID_NONE || room_uid == UID_BROADCAST) {
        return ESP_ERR_INVALID_ARG;
    }
    _room_uid = room_uid;
    for (auto& r : _relays) {
        r = RelayEntry{};
    }

    /*
     * Adopt whatever the identity already knows. A room controller that has
     * been paired before must come back up paired, without waiting for the
     * main to say anything - the room works either way, but relaying should
     * resume immediately rather than after a discovery round.
     */
    const uint16_t stored_main = DeviceIdentity::instance().mainUid();
    _main_uid                  = uidIsAssignable(stored_main) ? stored_main : UID_NONE;
    _mode                      = uidIsAssignable(_main_uid) ? RoomControllerMode::PAIRED_TO_MAIN
                                                            : RoomControllerMode::STANDALONE;

    _last_list_ms = 0;
    _ready        = true;
    _stats        = Stats{};

    if (isStandalone()) {
        ESP_LOGI(TAG, "room 0x%04X up, standalone", _room_uid);
    } else {
        ESP_LOGI(TAG, "room 0x%04X up, paired to main 0x%04X", _room_uid, _main_uid);
    }
    return ESP_OK;
}

/* ─── Mode ───────────────────────────────────────────────────────────────── */

esp_err_t RoomControllerAgent::adoptMain(uint16_t main_uid) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!uidIsAssignable(main_uid)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (_mode == RoomControllerMode::PAIRED_TO_MAIN && _main_uid == main_uid) {
        return ESP_OK; /* already adopted by this main */
    }

    _main_uid = main_uid;
    _mode     = RoomControllerMode::PAIRED_TO_MAIN;
    DeviceIdentity::instance().setMainUid(main_uid);

    ESP_LOGI(TAG, "adopted by main 0x%04X", main_uid);
    if (_on_mode) {
        _on_mode(_mode, _main_uid);
    }

    /* Tell it what is here straight away, rather than making it wait for the
     * next scheduled publish. */
    publishDeviceList();
    return ESP_OK;
}

esp_err_t RoomControllerAgent::releaseMain() {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    _main_uid = UID_NONE;
    _mode     = RoomControllerMode::STANDALONE;
    DeviceIdentity::instance().setMainUid(UID_NONE);

    /* Relays in flight were on behalf of a main we no longer answer to. */
    for (auto& r : _relays) {
        r = RelayEntry{};
    }

    ESP_LOGI(TAG, "standalone - the room carries on unchanged");
    if (_on_mode) {
        _on_mode(_mode, UID_NONE);
    }
    return ESP_OK;
}

/* ─── Inventory ──────────────────────────────────────────────────────────── */

uint16_t RoomControllerAgent::localDeviceCount() const {
    uint16_t n = 0;
    DeviceDirectory::instance().forEachInRoom(_room_uid, [&n](const DeviceEntry&) {
        n++;
        return true;
    });
    return n;
}

bool RoomControllerAgent::isLocalDevice(uint16_t uid) const {
    if (!uidIsAssignable(uid)) {
        return false;
    }
    const DeviceEntry* e = DeviceDirectory::instance().find(uid);
    return e != nullptr && e->room_uid == _room_uid;
}

esp_err_t RoomControllerAgent::publishDeviceList() {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (isStandalone()) {
        /* Nobody to tell. Not an error - it is the normal state. */
        return ESP_ERR_INVALID_STATE;
    }

    /* Gather first so the total is known before the first fragment goes out;
     * a receiver that sees total_count on fragment zero can size its table
     * once instead of growing it. */
    static DeviceListEntry entries[MAX_DEVICES_PER_ROOM];
    uint8_t total = 0;
    DeviceDirectory::instance().forEachInRoom(_room_uid, [&](const DeviceEntry& d) {
        if (total >= MAX_DEVICES_PER_ROOM) {
            return false;
        }
        entries[total].uid                  = d.uid;
        entries[total].device_type          = static_cast<uint8_t>(d.type);
        entries[total].supported_transports = d.supported_transports;
        total++;
        return true;
    });

    Protocol& proto = Protocol::instance();
    uint8_t sent    = 0;
    uint8_t frag    = 0;

    do {
        const uint8_t chunk = (total - sent > DEVICE_LIST_ENTRIES_MAX)
                                      ? DEVICE_LIST_ENTRIES_MAX
                                      : static_cast<uint8_t>(total - sent);
        const esp_err_t rc  = proto.sendDeviceList(_main_uid, entries + sent, chunk, total, frag);
        if (rc != ESP_OK) {
            ESP_LOGW(TAG, "device list fragment %u failed: %s", frag, esp_err_to_name(rc));
            return rc;
        }
        sent += chunk;
        frag++;
        /* An empty room still publishes one frame, so the main learns the room
         * exists and is simply empty rather than assuming it is unreachable. */
    } while (sent < total);

    _last_list_ms = nowMs();
    _stats.lists_published++;
    ESP_LOGI(TAG, "published %u devices to main 0x%04X in %u fragment(s)", total, _main_uid, frag);
    return ESP_OK;
}

/* ─── Relaying ───────────────────────────────────────────────────────────── */

RelayEntry* RoomControllerAgent::relaySlot() {
    for (auto& r : _relays) {
        if (!r.used) {
            return &r;
        }
    }
    return nullptr;
}

RelayEntry* RoomControllerAgent::findRelay(uint8_t seq_id, uint16_t target_uid) {
    for (auto& r : _relays) {
        if (r.used && r.seq_id == seq_id && r.target_uid == target_uid) {
            return &r;
        }
    }
    return nullptr;
}

void RoomControllerAgent::expireRelays() {
    const uint32_t now = nowMs();
    for (auto& r : _relays) {
        if (r.used && (now - r.at_ms) > RELAY_TIMEOUT_MS) {
            ESP_LOGD(TAG, "relay to 0x%04X seq %u never answered", r.target_uid, r.seq_id);
            r = RelayEntry{};
            _stats.relay_timeouts++;
        }
    }
}

uint8_t RoomControllerAgent::relaysInFlight() const {
    uint8_t n = 0;
    for (const auto& r : _relays) {
        if (r.used) {
            n++;
        }
    }
    return n;
}

bool RoomControllerAgent::onForeignMessage(const MessagePacket& pkt, Transport via,
                                           const uint8_t* link_addr) {
    (void)via;
    (void)link_addr;

    if (!_ready || !isLocalDevice(pkt.dst_uid)) {
        return false; /* not ours to carry */
    }

    /*
     * Only relay for the main controller. Relaying for anyone who happens to
     * be transmitting would turn the room controller into an open repeater,
     * and a neighbouring home's traffic could reach these devices.
     */
    if (isStandalone() || pkt.src_uid != _main_uid) {
        ESP_LOGD(TAG, "not relaying for 0x%04X", pkt.src_uid);
        return false;
    }

    RelayEntry* slot = relaySlot();
    if (slot == nullptr) {
        expireRelays();
        slot = relaySlot();
        if (slot == nullptr) {
            ESP_LOGW(TAG, "relay table full (%u)", static_cast<unsigned>(MAX_RELAYS));
            return false;
        }
    }

    slot->seq_id     = pkt.seq_id;
    slot->origin_uid = pkt.src_uid;
    slot->target_uid = pkt.dst_uid;
    slot->at_ms      = nowMs();
    slot->used       = true;

    /*
     * Forwarded without ACK, and without rewriting src_uid. Keeping the
     * original sender means the device's reply is addressed to the main
     * controller, which is what onForeignAck() then relays back. Using send()
     * here instead would block this task for up to 15 s inside a receive path.
     */
    const esp_err_t rc =
            Protocol::instance().sendNoAck(pkt.dst_uid, static_cast<DeviceType>(pkt.device_type),
                                           pkt.function_code, pkt.params, pkt.param_len);

    if (rc != ESP_OK) {
        ESP_LOGW(TAG, "relay to 0x%04X failed: %s", pkt.dst_uid, esp_err_to_name(rc));
        *slot = RelayEntry{};
        return false;
    }

    _stats.relayed++;
    ESP_LOGD(TAG, "relayed 0x%04X -> 0x%04X seq %u", pkt.src_uid, pkt.dst_uid, pkt.seq_id);
    return true;
}

bool RoomControllerAgent::onForeignAck(const AckPacket& pkt, Transport via,
                                       const uint8_t* link_addr) {
    (void)via;
    (void)link_addr;

    if (!_ready) {
        return false;
    }

    /*
     * Match on both sequence and source. Sequence alone is only 8 bits and is
     * per-sender, so two devices could legitimately be using the same value;
     * relaying the wrong one would hand the main controller a reply that
     * appears to come from a device it never addressed.
     */
    RelayEntry* r = findRelay(pkt.seq_id, pkt.src_uid);
    if (r == nullptr) {
        return false;
    }

    AckPacket relayed;
    protoBuildAck(relayed, pkt.src_uid, r->origin_uid, pkt.seq_id,
                  static_cast<AckStatus>(pkt.status));

    /*
     * Sent as a raw frame so src_uid stays the device's, not ours. The main
     * controller matches ACKs on the source it addressed, so rewriting it here
     * would make every relayed reply unmatched and every relayed command time
     * out.
     */
    const esp_err_t rc = Protocol::instance().sendAckFrame(relayed, r->origin_uid);

    const uint16_t origin = r->origin_uid;
    *r                    = RelayEntry{};

    if (rc != ESP_OK) {
        ESP_LOGW(TAG, "could not relay ack to 0x%04X: %s", origin, esp_err_to_name(rc));
        return true; /* claimed regardless; nobody else wants it */
    }

    _stats.relay_acks++;
    ESP_LOGD(TAG, "relayed ack 0x%04X -> 0x%04X seq %u", pkt.src_uid, origin, pkt.seq_id);
    return true;
}

/* ─── Periodic ───────────────────────────────────────────────────────────── */

void RoomControllerAgent::update() {
    if (!_ready) {
        return;
    }

    expireRelays();

    if (isStandalone()) {
        return;
    }

    const uint32_t now = nowMs();
    if (_last_list_ms == 0 || (now - _last_list_ms) > DEVICE_LIST_INTERVAL_MS) {
        /* Re-publish periodically so a main controller that rebooted, or was
         * added later, converges without anyone having to trigger it. */
        publishDeviceList();
    }
}
