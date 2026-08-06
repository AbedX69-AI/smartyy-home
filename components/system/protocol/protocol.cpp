/*
 * =============================================================================
 * FILE:        protocol.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — messaging core and transport fallback chain.
 *
 * =============================================================================
 */

#include "protocol.h"

#include <cstring>

#include "esp_log.h"

#include "device_identity.h"
#include "secure_channel.h"

static const char* TAG = "proto";

/*
 * Guards the _pending_* ACK-matching fields, which are written by the task
 * inside send() and read by whichever task runs ingest() (usually a radio
 * callback). The window is a handful of instructions, so a spinlock is
 * cheaper and safer here than another mutex — and it is ISR-safe, which
 * matters because some transport drivers dispatch from an ISR context.
 */
static portMUX_TYPE s_pending_lock = portMUX_INITIALIZER_UNLOCKED;

Protocol& Protocol::instance() {
    static Protocol inst;
    return inst;
}

Protocol::~Protocol() {
    end();
}

/* ─── Setup ──────────────────────────────────────────────────────────────── */

esp_err_t Protocol::begin() {
    if (_ready) {
        return ESP_OK;
    }

    _send_mutex = xSemaphoreCreateMutex();
    if (_send_mutex == nullptr) {
        ESP_LOGE(TAG, "send mutex alloc failed");
        return ESP_ERR_NO_MEM;
    }

    /*
     * Binary rather than counting: at most one ACK is ever outstanding, and a
     * duplicate ACK for the same seq must not leave a token behind that would
     * make the *next* send() return instantly.
     */
    _ack_signal = xSemaphoreCreateBinary();
    if (_ack_signal == nullptr) {
        vSemaphoreDelete(_send_mutex);
        _send_mutex = nullptr;
        ESP_LOGE(TAG, "ack signal alloc failed");
        return ESP_ERR_NO_MEM;
    }

    _seq_counter = 0;
    _ready       = true;
    resetStats();

    ESP_LOGI(TAG, "protocol v%u up (frame max %u B, ack timeout %u ms)",
             static_cast<unsigned>(PROTO_VERSION), static_cast<unsigned>(PROTO_FRAME_MAX),
             static_cast<unsigned>(_ack_timeout_ms));
    return ESP_OK;
}

void Protocol::end() {
    if (!_ready) {
        return;
    }
    _ready = false;

    if (_ack_signal != nullptr) {
        vSemaphoreDelete(_ack_signal);
        _ack_signal = nullptr;
    }
    if (_send_mutex != nullptr) {
        vSemaphoreDelete(_send_mutex);
        _send_mutex = nullptr;
    }
}

void Protocol::registerTransport(Transport t, TransportBroadcastFn broadcast_fn,
                                 TransportUnicastFn unicast_fn) {
    if (t >= Transport::COUNT || !broadcast_fn) {
        ESP_LOGE(TAG, "registerTransport: bad arguments");
        return;
    }
    TransportSlot& slot = _transports[static_cast<size_t>(t)];
    slot.broadcast      = std::move(broadcast_fn);
    slot.unicast        = std::move(unicast_fn);
    slot.registered     = true;
    slot.available      = true;
    ESP_LOGI(TAG, "transport %s registered%s", transportName(t),
             slot.unicast ? " (unicast capable)" : " (broadcast only)");
}

void Protocol::setTransportAvailable(Transport t, bool available) {
    if (t >= Transport::COUNT) {
        return;
    }
    TransportSlot& slot = _transports[static_cast<size_t>(t)];
    if (slot.registered && slot.available != available) {
        slot.available = available;
        ESP_LOGI(TAG, "transport %s is now %s", transportName(t), available ? "up" : "down");
    }
}

bool Protocol::transportReady(Transport t) const {
    if (t >= Transport::COUNT) {
        return false;
    }
    const TransportSlot& slot = _transports[static_cast<size_t>(t)];
    return slot.registered && slot.available;
}

void Protocol::setPeerLookup(PeerLookupFn fn) {
    _peer_lookup = std::move(fn);
}
void Protocol::setCommandHandler(CommandHandlerFn fn) {
    _on_command = std::move(fn);
}
void Protocol::setStateHandler(StateHandlerFn fn) {
    _on_state = std::move(fn);
}
void Protocol::setAnnounceHandler(AnnounceHandlerFn fn) {
    _on_announce = std::move(fn);
}
void Protocol::setHeartbeatHandler(HeartbeatHandlerFn fn) {
    _on_heartbeat = std::move(fn);
}
void Protocol::setDeviceListHandler(DeviceListHandlerFn fn) {
    _on_device_list = std::move(fn);
}
void Protocol::setAckHandler(AckHandlerFn fn) {
    _on_ack = std::move(fn);
}
void Protocol::setPeerSeenCallback(PeerSeenFn fn) {
    _on_peer_seen = std::move(fn);
}
void Protocol::setForeignMessageHandler(ForeignMessageFn fn) {
    _on_foreign = std::move(fn);
}
void Protocol::setForeignAckHandler(ForeignAckFn fn) {
    _on_foreign_ack = std::move(fn);
}

void Protocol::setAckTimeout(uint32_t ms) {
    if (ms >= 100 && ms <= 30000) {
        _ack_timeout_ms = ms;
    } else {
        ESP_LOGW(TAG, "ack timeout %u ms out of range [100, 30000], ignored",
                 static_cast<unsigned>(ms));
    }
}

void Protocol::resetStats() {
    _stats = Stats{};
}

uint8_t Protocol::nextSeq() {
    /* Wraps at 256, which is fine: only one unicast is ever outstanding, so
     * a sequence id cannot collide with another in-flight message. */
    return ++_seq_counter;
}

/* ─── Transport selection ────────────────────────────────────────────────── */

/**
 * @brief Can @p t carry a frame to @p route right now?
 *
 * A peer that has never announced reports supported_transports == 0. Treating
 * that as "supports nothing" would make it permanently unreachable, so an
 * empty mask is read as "unknown — try anything that is up".
 */
static bool transportViable(const Protocol& proto, Transport t, const PeerRoute& route) {
    if (!proto.transportReady(t)) {
        return false;
    }
    if (route.supported_transports == 0) {
        return true;
    }
    return (route.supported_transports & TRANSPORT_BIT(t)) != 0;
}

/*
 * ─── Encryption ──────────────────────────────────────────────────────────
 *
 * When a network key is provisioned, every outbound frame is sealed with
 * AES-256-GCM and every inbound frame must authenticate — fail-secure, the
 * same contract v1 established. Encryption sits *below* framing, so the
 * packet structs never see ciphertext and the parser is unchanged.
 *
 * THE ONE EXCEPTION: AnnouncementPacket.
 *
 * A factory-fresh device has no network key, so on an encrypted network its
 * announcements would be dropped and it could never be paired at all. The
 * announcement is therefore accepted in plaintext. That is safe because it
 * carries no secrets and confers no authority — it says "a LIGHT exists and
 * wants to pair", nothing more, and every command that follows still has to
 * authenticate. It cannot be used to control anything.
 *
 * The network key is NOT sent over the air in response. It must be
 * provisioned out of band (at flash time, or through the controller's setup
 * portal) before a device can join an encrypted network. Shipping the key
 * over a plaintext pairing exchange would hand it to anyone listening.
 * See docs/protocol/PROTOCOL-V2.md.
 */

/**
 * @brief Seal @p pkt into @p wire if a key is provisioned, else copy it.
 * @return Bytes to transmit, or 0 if encryption failed (abort the send).
 */
static size_t sealForWire(const uint8_t* pkt, size_t len, uint8_t* wire) {
    SecureChannel& sc = SecureChannel::instance();
    if (!sc.enabled()) {
        std::memcpy(wire, pkt, len);
        return len;
    }
    size_t out_len = 0;
    if (sc.encrypt(pkt, len, wire, &out_len) != ESP_OK) {
        ESP_LOGE(TAG, "encrypt failed; dropping frame");
        return 0;
    }
    return out_len;
}

esp_err_t Protocol::emit(Transport t, const PeerRoute& route, const uint8_t* data, size_t len) {
    TransportSlot& slot = _transports[static_cast<size_t>(t)];

    uint8_t wire[SecureChannel::MAX_FRAME];
    const size_t wire_len = sealForWire(data, len, wire);
    if (wire_len == 0) {
        return ESP_FAIL;
    }

    /* Unicast when we can: it is cheaper and does not wake every other node. */
    if (slot.unicast && route.link_addr_valid) {
        return slot.unicast(route.link_addr, wire, wire_len);
    }
    if (slot.broadcast) {
        return slot.broadcast(wire, wire_len);
    }
    return ESP_ERR_INVALID_STATE;
}

/** @brief Broadcast @p data on every ready transport, sealing it first. */
esp_err_t Protocol::emitBroadcast(const uint8_t* data, size_t len) {
    uint8_t wire[SecureChannel::MAX_FRAME];
    const size_t wire_len = sealForWire(data, len, wire);
    if (wire_len == 0) {
        return ESP_FAIL;
    }

    bool any = false;
    for (uint8_t i = 0; i < static_cast<uint8_t>(Transport::COUNT); i++) {
        if (!transportReady(static_cast<Transport>(i))) {
            continue;
        }
        if (_transports[i].broadcast(wire, wire_len) == ESP_OK) {
            any = true;
        }
    }
    return any ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t Protocol::attempt(Transport t, const PeerRoute& route, const uint8_t* frame, size_t len,
                            uint8_t seq, AckStatus* out_status) {
    /* Arm the ACK matcher before transmitting, or a fast peer could reply
     * before we are listening for it. */
    portENTER_CRITICAL(&s_pending_lock);
    _pending_seq    = seq;
    _pending_uid    = route.uid;
    _pending_status = static_cast<uint8_t>(AckStatus::FAIL);
    _pending_active = true;
    portEXIT_CRITICAL(&s_pending_lock);

    /* Drain any stale token from a previous attempt that timed out just as
     * its ACK landed. */
    xSemaphoreTake(_ack_signal, 0);

    const esp_err_t tx = emit(t, route, frame, len);
    if (tx != ESP_OK) {
        portENTER_CRITICAL(&s_pending_lock);
        _pending_active = false;
        portEXIT_CRITICAL(&s_pending_lock);
        ESP_LOGD(TAG, "%s tx to 0x%04X failed: %s", transportName(t), route.uid,
                 esp_err_to_name(tx));
        return ESP_ERR_TIMEOUT; /* Treated as "this transport did not work". */
    }

    const bool acked = xSemaphoreTake(_ack_signal, pdMS_TO_TICKS(_ack_timeout_ms)) == pdTRUE;

    portENTER_CRITICAL(&s_pending_lock);
    _pending_active      = false;
    const uint8_t status = _pending_status;
    portEXIT_CRITICAL(&s_pending_lock);

    if (!acked) {
        _stats.ack_timeout++;
        ESP_LOGD(TAG, "%s to 0x%04X seq %u: no ack in %u ms", transportName(t), route.uid, seq,
                 static_cast<unsigned>(_ack_timeout_ms));
        return ESP_ERR_TIMEOUT;
    }

    const AckStatus st = static_cast<AckStatus>(status);
    if (out_status != nullptr) {
        *out_status = st;
    }
    if (st == AckStatus::OK) {
        _stats.ack_ok++;
        return ESP_OK;
    }

    /*
     * The peer answered, so the transport works — the *command* was refused.
     * Returning ESP_FAIL rather than ESP_ERR_TIMEOUT stops the fallback chain
     * here: retrying a rejected command on another radio would just collect
     * the same rejection five times.
     */
    _stats.ack_fail++;
    ESP_LOGW(TAG, "0x%04X rejected seq %u: %s", route.uid, seq, ackStatusName(st));
    return ESP_FAIL;
}

/* ─── Send ───────────────────────────────────────────────────────────────── */

esp_err_t Protocol::send(uint16_t dst_uid, DeviceType type, uint8_t function_code,
                         const uint8_t* params, uint8_t len, AckStatus* out_status) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (dst_uid == UID_BROADCAST || dst_uid == UID_NONE) {
        ESP_LOGE(TAG, "send() needs a real uid; use broadcast() instead");
        return ESP_ERR_INVALID_ARG;
    }
    if (len > PROTO_PARAM_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!_peer_lookup) {
        ESP_LOGE(TAG, "no peer lookup registered");
        return ESP_ERR_INVALID_STATE;
    }

    PeerRoute route;
    if (!_peer_lookup(dst_uid, route)) {
        ESP_LOGW(TAG, "no route to 0x%04X", dst_uid);
        return ESP_ERR_NOT_FOUND;
    }
    route.uid = dst_uid;

    xSemaphoreTake(_send_mutex, portMAX_DELAY);

    const uint8_t seq = nextSeq();
    MessagePacket pkt;
    if (!protoBuildMessage(pkt, DeviceIdentity::instance().uid(), dst_uid, type, function_code, seq,
                           params, len)) {
        xSemaphoreGive(_send_mutex);
        return ESP_ERR_INVALID_ARG;
    }
    const uint8_t* frame = reinterpret_cast<const uint8_t*>(&pkt);

    _stats.tx_messages++;

    esp_err_t rc                                      = ESP_ERR_TIMEOUT;
    uint8_t attempts                                  = 0;
    bool tried[static_cast<size_t>(Transport::COUNT)] = {false};

    /* 1. The transport that worked last time. */
    const Transport preferred = route.default_transport;
    if (preferred < Transport::COUNT && transportViable(*this, preferred, route)) {
        tried[static_cast<size_t>(preferred)] = true;
        attempts++;
        rc = attempt(preferred, route, frame, sizeof(pkt), seq, out_status);
    }

    /* 2. Everything else, in Transport order, until something answers. */
    if (rc == ESP_ERR_TIMEOUT) {
        for (uint8_t i = 0;
             i < static_cast<uint8_t>(Transport::COUNT) && attempts < PROTO_MAX_ATTEMPTS; i++) {
            const Transport t = static_cast<Transport>(i);
            if (tried[i] || !transportViable(*this, t, route)) {
                continue;
            }
            tried[i] = true;
            attempts++;
            _stats.tx_retries++;

            ESP_LOGD(TAG, "falling back to %s for 0x%04X", transportName(t), dst_uid);
            rc = attempt(t, route, frame, sizeof(pkt), seq, out_status);
            if (rc != ESP_ERR_TIMEOUT) {
                if (rc == ESP_OK) {
                    /*
                     * No need to tell the registry which transport won — the
                     * peer's ACK came back through ingest(), which already
                     * fired the peer-seen callback with the transport the ACK
                     * actually arrived on. That is better evidence than the
                     * one we transmitted over, since the return path is what
                     * the next message needs to work.
                     */
                    ESP_LOGI(TAG, "0x%04X reached via %s", dst_uid, transportName(t));
                }
                break;
            }
        }
    }

    if (rc == ESP_ERR_TIMEOUT && attempts == 0) {
        ESP_LOGW(TAG,
                 "0x%04X unreachable: no viable transport "
                 "(peer mask 0x%02X)",
                 dst_uid, route.supported_transports);
    } else if (rc == ESP_ERR_TIMEOUT) {
        ESP_LOGW(TAG, "0x%04X unreachable after %u transport attempts", dst_uid,
                 static_cast<unsigned>(attempts));
    }

    xSemaphoreGive(_send_mutex);
    return rc;
}

esp_err_t Protocol::sendNoAck(uint16_t dst_uid, DeviceType type, uint8_t function_code,
                              const uint8_t* params, uint8_t len) {
    if (!_ready || len > PROTO_PARAM_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    PeerRoute route;
    if (_peer_lookup && _peer_lookup(dst_uid, route)) {
        route.uid = dst_uid;
    } else {
        /* Unknown peer: fall back to a broadcast on whatever is up. */
        route     = PeerRoute{};
        route.uid = dst_uid;
    }

    MessagePacket pkt;
    if (!protoBuildMessage(pkt, DeviceIdentity::instance().uid(), dst_uid, type, function_code,
                           nextSeq(), params, len)) {
        return ESP_ERR_INVALID_ARG;
    }

    const Transport t = route.default_transport;
    if (t < Transport::COUNT && transportViable(*this, t, route)) {
        _stats.tx_messages++;
        return emit(t, route, reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt));
    }

    /* Default transport is down — try any that is up rather than dropping. */
    for (uint8_t i = 0; i < static_cast<uint8_t>(Transport::COUNT); i++) {
        const Transport alt = static_cast<Transport>(i);
        if (transportViable(*this, alt, route)) {
            _stats.tx_messages++;
            return emit(alt, route, reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt));
        }
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t Protocol::broadcast(DeviceType type, uint8_t function_code, const uint8_t* params,
                              uint8_t len) {
    if (!_ready || len > PROTO_PARAM_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    MessagePacket pkt;
    if (!protoBuildMessage(pkt, DeviceIdentity::instance().uid(), UID_BROADCAST, type,
                           function_code, nextSeq(), params, len)) {
        return ESP_ERR_INVALID_ARG;
    }

    const esp_err_t rc = emitBroadcast(reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt));
    if (rc == ESP_OK) {
        _stats.tx_broadcasts++;
    }
    return rc;
}

esp_err_t Protocol::sendStateResponse(uint16_t dst_uid, const uint8_t* state, uint8_t len) {
    return sendNoAck(dst_uid, DeviceIdentity::instance().type(),
                     static_cast<uint8_t>(FnCommon::STATE_RESPONSE), state, len);
}

esp_err_t Protocol::sendAnnouncement() {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    DeviceIdentity& me = DeviceIdentity::instance();
    AnnouncementPacket pkt;
    protoBuildAnnouncement(pkt, me.uid(), me.type(), me.supportedTransports(), me.fwVersion(),
                           me.hwRevision(), me.isPaired() ? STATE_ONLINE : STATE_PAIRING,
                           /*capabilities=*/0, me.roomUid());

    const esp_err_t rc = sendAnnouncementFrame(pkt);
    ESP_LOGD(TAG, "announced uid=0x%04X type=%s", me.uid(), deviceTypeName(me.type()));
    return rc;
}

esp_err_t Protocol::sendAckFrame(const AckPacket& pkt, uint16_t route_to) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    const uint8_t* frame = reinterpret_cast<const uint8_t*>(&pkt);

    PeerRoute route;
    if (uidIsAssignable(route_to) && _peer_lookup && _peer_lookup(route_to, route)) {
        route.uid = route_to;
        if (transportViable(*this, route.default_transport, route)) {
            return emit(route.default_transport, route, frame, sizeof(pkt));
        }
    }
    /* Unknown route: broadcast rather than drop. The recipient filters on
     * dst_uid anyway, and a relayed ACK that never arrives costs the sender a
     * full fallback chain. */
    return emitBroadcast(frame, sizeof(pkt));
}

esp_err_t Protocol::sendAnnouncementFrame(const AnnouncementPacket& pkt) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    return emitBroadcast(reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt));
}

esp_err_t Protocol::sendHeartbeat(uint16_t dst_uid, uint8_t status_flags, const uint8_t* status,
                                  uint8_t len) {
    if (!_ready || len > PROTO_PARAM_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    DeviceIdentity& me = DeviceIdentity::instance();
    HeartbeatPacket pkt;
    if (!protoBuildHeartbeat(pkt, me.uid(), dst_uid, me.type(), status_flags, nextSeq(), status,
                             len)) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint8_t* frame = reinterpret_cast<const uint8_t*>(&pkt);

    if (dst_uid == UID_BROADCAST) {
        return emitBroadcast(frame, sizeof(pkt));
    }

    PeerRoute route;
    if (_peer_lookup && _peer_lookup(dst_uid, route)) {
        route.uid = dst_uid;
    } else {
        route     = PeerRoute{};
        route.uid = dst_uid;
    }

    /* Preferred transport first, then anything else that is up. Heartbeats
     * are not ACKed, so there is no fallback chain to walk — one shot. */
    if (route.default_transport < Transport::COUNT &&
        transportViable(*this, route.default_transport, route)) {
        return emit(route.default_transport, route, frame, sizeof(pkt));
    }
    for (uint8_t i = 0; i < static_cast<uint8_t>(Transport::COUNT); i++) {
        const Transport t = static_cast<Transport>(i);
        if (transportViable(*this, t, route)) {
            return emit(t, route, frame, sizeof(pkt));
        }
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t Protocol::sendDeviceList(uint16_t dst_uid, const DeviceListEntry* entries, uint8_t count,
                                   uint8_t total, uint8_t frag_index) {
    if (!_ready || entries == nullptr || count > DEVICE_LIST_ENTRIES_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    DeviceListPacket pkt;
    std::memset(&pkt, 0, sizeof(pkt));
    protoWritePreamble(reinterpret_cast<uint8_t*>(&pkt), PacketType::DEVICE_LIST);
    pkt.src_uid     = DeviceIdentity::instance().uid();
    pkt.entry_count = count;
    pkt.total_count = total;
    pkt.frag_index  = frag_index;
    std::memcpy(pkt.entries, entries, sizeof(DeviceListEntry) * count);

    const uint8_t* frame  = reinterpret_cast<const uint8_t*>(&pkt);
    const size_t wire_len = deviceListWireSize(count);

    PeerRoute route;
    if (dst_uid != UID_BROADCAST && _peer_lookup && _peer_lookup(dst_uid, route)) {
        route.uid = dst_uid;
        if (transportViable(*this, route.default_transport, route)) {
            return emit(route.default_transport, route, frame, wire_len);
        }
    }

    return emitBroadcast(frame, wire_len);
}

/* ─── Receive ────────────────────────────────────────────────────────────── */

esp_err_t Protocol::ingest(const uint8_t* data, size_t len, Transport via,
                           const uint8_t* link_addr) {
    if (!_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    /*
     * Authenticate and decrypt before parsing. See the encryption note above
     * for why a plaintext announcement is the single permitted exception.
     */
    uint8_t plain[SecureChannel::MAX_PLAIN];
    SecureChannel& sc = SecureChannel::instance();
    if (sc.enabled()) {
        size_t plain_len = 0;
        if (sc.decrypt(data, len, plain, &plain_len) == ESP_OK && plain_len <= PROTO_FRAME_MAX) {
            data = plain;
            len  = plain_len;
        } else {
            /*
             * The exemption is for a device that has no key yet, and only for
             * that. It is narrowed to announcements whose uid is still
             * unassigned.
             *
             * It used to cover every announcement, which was wrong: a device
             * that already holds a UID also already holds the network key, so
             * it has no reason to speak in the clear — while an attacker with
             * neither could send a plaintext announcement carrying a paired
             * device's UID and reach DeviceDirectory::applyAnnouncement(),
             * which overwrites that device's transport mask, firmware version
             * and hardware revision, and persists them. Zeroing a transport
             * mask makes the controller consider the device unreachable on
             * every radio, and the damage survives a reboot.
             *
             * The rationale for the hole was that an announcement "carries no
             * secrets and confers no authority". The first half was true; the
             * second was not.
             */
            PacketType bootstrap;
            bool is_pairing_announce = false;
            if (protoInspect(data, len, &bootstrap) == ProtoParse::OK &&
                bootstrap == PacketType::ANNOUNCE) {
                AnnouncementPacket peek;
                std::memcpy(&peek, data, sizeof(peek));
                is_pairing_announce = !uidIsAssignable(peek.uid);
            }
            if (!is_pairing_announce) {
                _stats.rx_dropped++;
                ESP_LOGD(TAG, "dropped unauthenticated %u B frame from %s",
                         static_cast<unsigned>(len), transportName(via));
                return ESP_ERR_INVALID_MAC;
            }
            ESP_LOGD(TAG, "accepting plaintext announcement (pairing bootstrap)");
        }
    }

    PacketType type;
    const ProtoParse parse = protoInspect(data, len, &type);
    if (parse != ProtoParse::OK) {
        _stats.rx_dropped++;
        ESP_LOGD(TAG, "dropped %u B from %s: %s", static_cast<unsigned>(len), transportName(via),
                 protoParseName(parse));
        return ESP_ERR_INVALID_CRC;
    }

    _stats.rx_frames++;
    const uint16_t self = DeviceIdentity::instance().uid();

    switch (type) {
        case PacketType::MESSAGE: {
            MessagePacket pkt;
            std::memcpy(&pkt, data, sizeof(pkt));

            if (_on_peer_seen && uidIsAssignable(pkt.src_uid)) {
                _on_peer_seen(pkt.src_uid, via, link_addr);
            }

            if (pkt.dst_uid == self || pkt.dst_uid == UID_BROADCAST) {
                handleMessage(pkt, via, link_addr);
                return ESP_OK;
            }
            /* Not ours — a room controller may still want to relay it. */
            if (_on_foreign && _on_foreign(pkt, via, link_addr)) {
                return ESP_OK;
            }
            _stats.rx_dropped++;
            return ESP_ERR_NOT_FOUND;
        }

        case PacketType::ACK: {
            AckPacket pkt;
            std::memcpy(&pkt, data, sizeof(pkt));
            if (pkt.dst_uid != self && pkt.dst_uid != UID_BROADCAST) {
                /* Not ours. A room controller that forwarded the original
                 * command needs this to reach the sender it was relayed for. */
                if (_on_foreign_ack && _on_foreign_ack(pkt, via, link_addr)) {
                    return ESP_OK;
                }
                _stats.rx_dropped++;
                return ESP_ERR_NOT_FOUND;
            }
            if (_on_peer_seen && uidIsAssignable(pkt.src_uid)) {
                _on_peer_seen(pkt.src_uid, via, link_addr);
            }
            handleAck(pkt);
            return ESP_OK;
        }

        case PacketType::ANNOUNCE: {
            AnnouncementPacket pkt;
            std::memcpy(&pkt, data, sizeof(pkt));
            /* Announcements are always broadcast; anyone may act on them,
             * but only a controller will have a handler installed. */
            if (_on_announce) {
                _on_announce(pkt, via, link_addr);
            }
            return ESP_OK;
        }

        case PacketType::HEARTBEAT: {
            HeartbeatPacket pkt;
            std::memcpy(&pkt, data, sizeof(pkt));
            if (pkt.dst_uid != self && pkt.dst_uid != UID_BROADCAST) {
                _stats.rx_dropped++;
                return ESP_ERR_NOT_FOUND;
            }
            if (_on_peer_seen && uidIsAssignable(pkt.src_uid)) {
                _on_peer_seen(pkt.src_uid, via, link_addr);
            }
            if (_on_heartbeat) {
                _on_heartbeat(pkt, via);
            }
            return ESP_OK;
        }

        case PacketType::DEVICE_LIST: {
            DeviceListPacket pkt;
            std::memset(&pkt, 0, sizeof(pkt));
            std::memcpy(&pkt, data, deviceListWireSize(data[6]));
            if (_on_peer_seen && uidIsAssignable(pkt.src_uid)) {
                _on_peer_seen(pkt.src_uid, via, link_addr);
            }
            if (_on_device_list) {
                _on_device_list(pkt, via);
            }
            return ESP_OK;
        }
    }

    _stats.rx_dropped++;
    return ESP_ERR_INVALID_CRC;
}

void Protocol::handleMessage(const MessagePacket& pkt, Transport via, const uint8_t* link_addr) {
    const DeviceType target_type = static_cast<DeviceType>(pkt.device_type);

    /* State reports carry data and are never ACKed. */
    if (fnIsStateReport(target_type, pkt.function_code)) {
        if (_on_state) {
            _on_state(pkt.src_uid, target_type, pkt.function_code, pkt.params, pkt.param_len);
        }
        return;
    }

    AckStatus status = AckStatus::NOT_SUPPORTED;
    if (_on_command) {
        status =
                _on_command(pkt.src_uid, target_type, pkt.function_code, pkt.params, pkt.param_len);
    }

    /*
     * Never ACK a broadcast. Twenty devices answering one WAKE_POLL in the
     * same millisecond is exactly the storm the fallback chain exists to
     * avoid causing.
     */
    if (pkt.dst_uid != UID_BROADCAST) {
        replyAck(pkt.src_uid, pkt.seq_id, status, via, link_addr);
    }
}

void Protocol::handleAck(const AckPacket& pkt) {
    bool matched = false;

    portENTER_CRITICAL(&s_pending_lock);
    if (_pending_active && pkt.seq_id == _pending_seq &&
        (pkt.src_uid == _pending_uid || _pending_uid == UID_BROADCAST)) {
        _pending_status = pkt.status;
        _pending_active = false;
        matched         = true;
    }
    portEXIT_CRITICAL(&s_pending_lock);

    if (matched) {
        xSemaphoreGive(_ack_signal);
    } else {
        /* Late ACK for an attempt that already timed out, or a duplicate.
         * Dropping it is correct — waking send() here would confuse the
         * *next* message's ACK matching. */
        ESP_LOGD(TAG, "unmatched ack from 0x%04X seq %u", pkt.src_uid, pkt.seq_id);
    }

    if (_on_ack) {
        _on_ack(pkt.src_uid, pkt.seq_id, static_cast<AckStatus>(pkt.status));
    }
}

void Protocol::replyAck(uint16_t dst_uid, uint8_t seq_id, AckStatus status, Transport via,
                        const uint8_t* link_addr) {
    AckPacket ack;
    protoBuildAck(ack, DeviceIdentity::instance().uid(), dst_uid, seq_id, status);

    /*
     * Reply on the transport the command arrived on, straight back to the
     * link address it came from. No registry lookup: a device that has just
     * been told its UID may not know anything about the sender yet, and the
     * ACK still has to reach it.
     */
    PeerRoute route;
    route.uid               = dst_uid;
    route.default_transport = via;
    if (link_addr != nullptr) {
        std::memcpy(route.link_addr, link_addr, PROTO_LINK_ADDR_LEN);
        route.link_addr_valid = true;
    }

    if (transportReady(via)) {
        emit(via, route, reinterpret_cast<const uint8_t*>(&ack), sizeof(ack));
        return;
    }
    emitBroadcast(reinterpret_cast<const uint8_t*>(&ack), sizeof(ack));
}

/* ─── Diagnostics ────────────────────────────────────────────────────────── */

void Protocol::logFrame(const char* prefix, const uint8_t* data, size_t len) {
    PacketType type;
    if (protoInspect(data, len, &type) != ProtoParse::OK) {
        ESP_LOGD(TAG, "%s <malformed %u B>", prefix, static_cast<unsigned>(len));
        return;
    }

    switch (type) {
        case PacketType::MESSAGE: {
            MessagePacket p;
            std::memcpy(&p, data, sizeof(p));
            const DeviceType dt = static_cast<DeviceType>(p.device_type);
            ESP_LOGD(TAG, "%s MSG 0x%04X->0x%04X %s.%s seq=%u len=%u", prefix, p.src_uid, p.dst_uid,
                     deviceTypeName(dt), functionName(dt, p.function_code), p.seq_id, p.param_len);
            break;
        }
        case PacketType::ACK: {
            AckPacket p;
            std::memcpy(&p, data, sizeof(p));
            ESP_LOGD(TAG, "%s ACK 0x%04X->0x%04X seq=%u %s", prefix, p.src_uid, p.dst_uid, p.seq_id,
                     ackStatusName(static_cast<AckStatus>(p.status)));
            break;
        }
        case PacketType::ANNOUNCE: {
            AnnouncementPacket p;
            std::memcpy(&p, data, sizeof(p));
            ESP_LOGD(TAG, "%s ANNOUNCE uid=0x%04X %s transports=0x%02X fw=%u.%u", prefix, p.uid,
                     deviceTypeName(static_cast<DeviceType>(p.device_type)), p.supported_transports,
                     static_cast<unsigned>(p.fw_version >> 8),
                     static_cast<unsigned>(p.fw_version & 0xFF));
            break;
        }
        case PacketType::HEARTBEAT: {
            HeartbeatPacket p;
            std::memcpy(&p, data, sizeof(p));
            ESP_LOGD(TAG, "%s BEAT 0x%04X->0x%04X flags=0x%02X len=%u", prefix, p.src_uid,
                     p.dst_uid, p.status_flags, p.status_len);
            break;
        }
        case PacketType::DEVICE_LIST: {
            DeviceListPacket p;
            std::memset(&p, 0, sizeof(p));
            std::memcpy(&p, data, deviceListWireSize(data[6]));
            ESP_LOGD(TAG, "%s DEVLIST from 0x%04X %u/%u frag=%u", prefix, p.src_uid, p.entry_count,
                     p.total_count, p.frag_index);
            break;
        }
    }
}
