/*
 * =============================================================================
 * FILE:        device_directory.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — UID-indexed device directory.
 *
 * =============================================================================
 */

#include "device_directory.h"

#include <cstdio>
#include <cstring>

#include "esp_log.h"
#include "esp_timer.h"

#include "config_store.h"

static const char* TAG = "directory";

namespace {

/**
 * One device as written to NVS.
 *
 * Only the fields pairing owns. Observed state (link address, last seen,
 * online flags) is deliberately excluded: it rebuilds itself from traffic
 * within one heartbeat interval, and persisting it would burn flash erase
 * cycles on data that is stale the moment it is written.
 */
struct __attribute__((packed)) PersistedDevice {
    uint16_t uid;
    uint8_t  type;
    uint16_t room_uid;
    uint8_t  supported_transports;
    uint16_t fw_version;
    uint8_t  hw_revision;
    char     name[REGISTRY_NAME_LEN];
};

constexpr const char* KEY_BLOB  = "dev_table";
constexpr const char* KEY_COUNT = "dev_count";

}  // namespace

DeviceDirectory& DeviceDirectory::instance() {
    static DeviceDirectory inst;
    return inst;
}

esp_err_t DeviceDirectory::begin() {
    if (_ready) {
        return ESP_OK;
    }
    ConfigStore& cfg = ConfigStore::instance();
    if (!cfg.isOpen()) {
        const esp_err_t err = cfg.begin();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "config store unavailable: %s", esp_err_to_name(err));
            return err;
        }
    }
    _ready = true;
    load();
    ESP_LOGI(TAG, "directory up: %u/%u devices", _count,
             static_cast<unsigned>(MAX_DEVICES));
    return ESP_OK;
}

/* ─── Slot helpers ───────────────────────────────────────────────────────── */

DeviceEntry* DeviceDirectory::findMutable(uint16_t uid) {
    if (!uidIsAssignable(uid)) {
        return nullptr;
    }
    for (auto& d : _devices) {
        if (d.used && d.uid == uid) {
            return &d;
        }
    }
    return nullptr;
}

const DeviceEntry* DeviceDirectory::find(uint16_t uid) const {
    return const_cast<DeviceDirectory*>(this)->findMutable(uid);
}

DeviceEntry* DeviceDirectory::findFreeSlot() {
    for (auto& d : _devices) {
        if (!d.used) {
            return &d;
        }
    }
    return nullptr;
}

void DeviceDirectory::notify(DirectoryEvent event, const DeviceEntry& entry) const {
    if (_on_event) {
        _on_event(event, entry);
    }
}

/* ─── Pairing ────────────────────────────────────────────────────────────── */

uint16_t DeviceDirectory::allocateUid() const {
    /*
     * Linear scan from the first non-controller UID. O(n) per allocation with
     * n <= 256, and allocation only happens when a human pairs a device, so
     * the simplicity is worth more than the speed.
     */
    for (uint32_t candidate = UID_DEVICE_FIRST; candidate <= UID_MAX; candidate++) {
        const uint16_t uid = static_cast<uint16_t>(candidate);
        if (find(uid) == nullptr) {
            return uid;
        }
    }
    ESP_LOGE(TAG, "UID space exhausted");
    return UID_BROADCAST;
}

esp_err_t DeviceDirectory::add(uint16_t uid, DeviceType type, const char* name,
                               uint16_t room_uid) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!uidIsAssignable(uid)) {
        ESP_LOGE(TAG, "refusing reserved uid 0x%04X", uid);
        return ESP_ERR_INVALID_ARG;
    }

    DeviceEntry* entry = findMutable(uid);
    const bool is_new = (entry == nullptr);

    if (is_new) {
        entry = findFreeSlot();
        if (entry == nullptr) {
            ESP_LOGE(TAG, "directory full (%u devices)",
                     static_cast<unsigned>(MAX_DEVICES));
            return ESP_ERR_NO_MEM;
        }
        *entry = DeviceEntry{};
        entry->uid  = uid;
        entry->used = true;
        _count++;
    }

    entry->type     = type;
    entry->room_uid = room_uid;
    if (name != nullptr && name[0] != '\0') {
        std::strncpy(entry->name, name, REGISTRY_NAME_LEN - 1);
        entry->name[REGISTRY_NAME_LEN - 1] = '\0';
    } else if (entry->name[0] == '\0') {
        std::snprintf(entry->name, REGISTRY_NAME_LEN, "%s-%04X",
                      deviceTypeName(type), uid);
    }

    save();
    ESP_LOGI(TAG, "%s '%s' uid=0x%04X room=0x%04X",
             is_new ? "paired" : "updated", entry->name, uid, room_uid);
    notify(is_new ? DirectoryEvent::ADDED : DirectoryEvent::UPDATED, *entry);
    return ESP_OK;
}

esp_err_t DeviceDirectory::remove(uint16_t uid) {
    DeviceEntry* entry = findMutable(uid);
    if (entry == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }

    const DeviceEntry copy = *entry;
    *entry = DeviceEntry{};
    _count--;
    save();

    ESP_LOGI(TAG, "unpaired '%s' uid=0x%04X", copy.name, uid);
    notify(DirectoryEvent::REMOVED, copy);
    return ESP_OK;
}

esp_err_t DeviceDirectory::rename(uint16_t uid, const char* name) {
    DeviceEntry* entry = findMutable(uid);
    if (entry == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    if (name == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    std::strncpy(entry->name, name, REGISTRY_NAME_LEN - 1);
    entry->name[REGISTRY_NAME_LEN - 1] = '\0';
    save();
    notify(DirectoryEvent::UPDATED, *entry);
    return ESP_OK;
}

esp_err_t DeviceDirectory::setRoom(uint16_t uid, uint16_t room_uid) {
    DeviceEntry* entry = findMutable(uid);
    if (entry == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    entry->room_uid = room_uid;
    save();
    notify(DirectoryEvent::UPDATED, *entry);
    return ESP_OK;
}

/* ─── Lookup ─────────────────────────────────────────────────────────────── */

bool DeviceDirectory::route(uint16_t uid, PeerRoute& out) const {
    const DeviceEntry* entry = find(uid);
    if (entry == nullptr) {
        return false;
    }
    out.uid                  = entry->uid;
    out.supported_transports = entry->supported_transports;
    out.default_transport    = entry->default_transport;
    out.link_addr_valid      = entry->link_addr_valid;
    if (entry->link_addr_valid) {
        std::memcpy(out.link_addr, entry->link_addr, PROTO_LINK_ADDR_LEN);
    }
    return true;
}

uint16_t DeviceDirectory::onlineCount() const {
    uint16_t n = 0;
    for (const auto& d : _devices) {
        if (d.used && d.isOnline()) {
            n++;
        }
    }
    return n;
}

void DeviceDirectory::forEach(const std::function<bool(const DeviceEntry&)>& fn) const {
    if (!fn) {
        return;
    }
    for (const auto& d : _devices) {
        if (d.used && !fn(d)) {
            return;
        }
    }
}

void DeviceDirectory::forEachInRoom(
        uint16_t room_uid, const std::function<bool(const DeviceEntry&)>& fn) const {
    if (!fn) {
        return;
    }
    for (const auto& d : _devices) {
        if (d.used && d.room_uid == room_uid && !fn(d)) {
            return;
        }
    }
}

/* ─── Observation ────────────────────────────────────────────────────────── */

void DeviceDirectory::peerSeen(uint16_t uid, Transport via,
                               const uint8_t* link_addr) {
    DeviceEntry* entry = findMutable(uid);
    if (entry == nullptr) {
        /* Unpaired chatter. A device joins the directory by being paired,
         * never by talking — otherwise a neighbour's node would appear in
         * the user's home just for being in range. */
        return;
    }

    const bool was_online = entry->isOnline();

    entry->last_seen_us = esp_timer_get_time();
    entry->state_flags |= STATE_ONLINE;

    if (via < Transport::COUNT) {
        entry->default_transport = via;
    }
    if (link_addr != nullptr) {
        std::memcpy(entry->link_addr, link_addr, PROTO_LINK_ADDR_LEN);
        entry->link_addr_valid = true;
    }

    if (!was_online) {
        ESP_LOGI(TAG, "'%s' (0x%04X) online via %s", entry->name, uid,
                 transportName(via));
        notify(DirectoryEvent::ONLINE, *entry);
    }
}

void DeviceDirectory::applyAnnouncement(const AnnouncementPacket& pkt) {
    DeviceEntry* entry = findMutable(pkt.uid);
    if (entry == nullptr) {
        return;   /* An unpaired announcement is the pairing flow's business. */
    }

    const bool changed = entry->supported_transports != pkt.supported_transports ||
                         entry->fw_version != pkt.fw_version ||
                         entry->hw_revision != pkt.hw_revision;

    entry->supported_transports = pkt.supported_transports;
    entry->fw_version           = pkt.fw_version;
    entry->hw_revision          = pkt.hw_revision;

    if (changed) {
        /*
         * Persist. These three fields are part of the durable record, not the
         * observed cache: the transport mask decides which radios the
         * fallback chain will even try, and a controller that forgot it on
         * reboot would blindly probe transports the device does not have.
         *
         * Guarded on `changed` so this is a rare write - a device's firmware
         * version and radio complement only move when it is reflashed - and
         * not one flash erase per announcement.
         */
        save();
        ESP_LOGI(TAG, "'%s' announced fw=%u.%u transports=0x%02X", entry->name,
                 static_cast<unsigned>(pkt.fw_version >> 8),
                 static_cast<unsigned>(pkt.fw_version & 0xFF),
                 pkt.supported_transports);
        notify(DirectoryEvent::UPDATED, *entry);
    }
}

void DeviceDirectory::applyHeartbeat(uint16_t uid, uint8_t status_flags) {
    DeviceEntry* entry = findMutable(uid);
    if (entry == nullptr) {
        return;
    }
    /* Preserve suppression, which the controller owns rather than the
     * device: a device does not get to decide it has been muted. */
    const uint8_t suppressed = entry->state_flags & STATE_SUPPRESSED;
    entry->state_flags = static_cast<uint8_t>(status_flags | STATE_ONLINE | suppressed);
    entry->last_seen_us = esp_timer_get_time();
}

void DeviceDirectory::setSuppressed(uint16_t uid, bool suppressed) {
    DeviceEntry* entry = findMutable(uid);
    if (entry == nullptr) {
        return;
    }
    if (suppressed) {
        entry->state_flags |= STATE_SUPPRESSED;
    } else {
        entry->state_flags = static_cast<uint8_t>(entry->state_flags & ~STATE_SUPPRESSED);
        /* Resuming restarts the silence clock, or the device would be swept
         * offline for the quiet time it was told to observe. */
        entry->last_seen_us = esp_timer_get_time();
    }
}

uint16_t DeviceDirectory::sweepStale() {
    const int64_t now    = esp_timer_get_time();
    const int64_t cutoff = static_cast<int64_t>(DEVICE_OFFLINE_MS) * 1000;
    uint16_t dropped = 0;

    for (auto& d : _devices) {
        if (!d.used || !d.isOnline()) {
            continue;
        }
        /* A suppressed device is silent because we told it to be. */
        if (d.isSuppressed()) {
            continue;
        }
        if (now - d.last_seen_us > cutoff) {
            d.state_flags = static_cast<uint8_t>(d.state_flags & ~STATE_ONLINE);
            dropped++;
            ESP_LOGW(TAG, "'%s' (0x%04X) offline - silent for %lld s", d.name,
                     d.uid, static_cast<long long>((now - d.last_seen_us) / 1000000));
            notify(DirectoryEvent::OFFLINE, d);
        }
    }
    return dropped;
}

/* ─── Persistence ────────────────────────────────────────────────────────── */

esp_err_t DeviceDirectory::save() const {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    /*
     * Written as one blob rather than a key per device. NVS keys cost 15
     * bytes of index each, and rewriting 256 of them on every pairing change
     * would be far more flash traffic than a single ~12 KB blob rewrite.
     */
    static PersistedDevice table[MAX_DEVICES];
    uint16_t n = 0;

    for (const auto& d : _devices) {
        if (!d.used || n >= MAX_DEVICES) {
            continue;
        }
        PersistedDevice& p = table[n++];
        p.uid                  = d.uid;
        p.type                 = static_cast<uint8_t>(d.type);
        p.room_uid             = d.room_uid;
        p.supported_transports = d.supported_transports;
        p.fw_version           = d.fw_version;
        p.hw_revision          = d.hw_revision;
        std::memcpy(p.name, d.name, REGISTRY_NAME_LEN);
    }

    ConfigStore& cfg = ConfigStore::instance();
    const esp_err_t err = cfg.setBlob(KEY_BLOB, table, sizeof(PersistedDevice) * n);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "save failed: %s", esp_err_to_name(err));
        return err;
    }
    cfg.setU16(KEY_COUNT, n);
    cfg.commit();
    return ESP_OK;
}

esp_err_t DeviceDirectory::load() {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    ConfigStore& cfg = ConfigStore::instance();
    const uint16_t n = cfg.getU16(KEY_COUNT, 0, 0, MAX_DEVICES);
    if (n == 0) {
        return ESP_OK;
    }

    static PersistedDevice table[MAX_DEVICES];
    size_t len = sizeof(PersistedDevice) * n;
    if (cfg.getBlob(KEY_BLOB, table, &len) != ESP_OK) {
        ESP_LOGW(TAG, "no stored device table");
        return ESP_ERR_NOT_FOUND;
    }

    /* A short read means a truncated or downgraded blob. Load what is
     * complete rather than reading past the end of the buffer. */
    const uint16_t usable = static_cast<uint16_t>(len / sizeof(PersistedDevice));
    if (usable != n) {
        ESP_LOGW(TAG, "device table truncated: %u of %u entries", usable, n);
    }

    for (auto& d : _devices) {
        d = DeviceEntry{};
    }
    _count = 0;

    for (uint16_t i = 0; i < usable && i < MAX_DEVICES; i++) {
        const PersistedDevice& p = table[i];
        if (!uidIsAssignable(p.uid)) {
            continue;   /* corrupt row */
        }
        DeviceEntry& d = _devices[_count++];
        d.uid                  = p.uid;
        d.type                 = static_cast<DeviceType>(p.type);
        d.room_uid             = p.room_uid;
        d.supported_transports = p.supported_transports;
        d.fw_version           = p.fw_version;
        d.hw_revision          = p.hw_revision;
        std::memcpy(d.name, p.name, REGISTRY_NAME_LEN);
        d.name[REGISTRY_NAME_LEN - 1] = '\0';
        d.used        = true;
        d.state_flags = STATE_OFFLINE;   /* prove liveness after a reboot */
    }

    ESP_LOGI(TAG, "loaded %u devices", _count);
    return ESP_OK;
}

esp_err_t DeviceDirectory::clear() {
    for (auto& d : _devices) {
        d = DeviceEntry{};
    }
    _count = 0;
    if (_ready) {
        ConfigStore::instance().eraseKey(KEY_BLOB);
        ConfigStore::instance().setU16(KEY_COUNT, 0);
        ConfigStore::instance().commit();
    }
    ESP_LOGW(TAG, "directory cleared");
    return ESP_OK;
}
