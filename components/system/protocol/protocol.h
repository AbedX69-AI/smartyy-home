/*
 * =============================================================================
 * FILE:        protocol.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x)
 * =============================================================================
 *
 * Protocol v2 — transport-agnostic messaging with an automatic fallback chain.
 *
 * =============================================================================
 * WHAT THIS LAYER OWNS
 * =============================================================================
 *
 *     Application  ("turn the kitchen light to 65%")
 *          |
 *     Protocol     <- you are here: framing, sequencing, ACKs, retries,
 *          |           transport selection and fallback
 *     Transports   ESP-NOW / BLE / WiFi / LoRa / Zigbee
 *
 * It does *not* own the device registry. Rather than reach into one, it asks
 * for routing through a caller-supplied PeerLookupFn, which keeps the protocol
 * unit-testable on a host with no registry, no NVS and no radios.
 *
 * =============================================================================
 * THE FALLBACK CHAIN
 * =============================================================================
 *
 * send() tries the peer's last-known-good transport first, then walks the
 * remaining transports in Transport order, skipping any the peer did not
 * advertise in its supported_transports bitmask:
 *
 *     default transport ---- ACK within 3s? ---- done, nothing else tried
 *            |
 *          timeout
 *            v
 *     ESP-NOW -> BLE -> WiFi -> LoRa -> Zigbee   (unsupported ones skipped)
 *            |
 *     all failed -> peer marked unreachable, ESP_ERR_TIMEOUT returned
 *
 * A transport that works is remembered, so the expensive walk happens once
 * after a peer moves rather than on every message.
 *
 * =============================================================================
 * THREADING
 * =============================================================================
 *
 * send() BLOCKS the calling task until an ACK arrives or the chain is
 * exhausted — up to ackTimeout() x 5 in the worst case. Call it from an
 * application task, never from a radio RX callback: ingest() is what feeds
 * ACKs back in, and if the RX path is blocked inside send() the ACK can never
 * be delivered and every attempt will time out.
 *
 * One unicast is outstanding at a time, serialised by an internal mutex.
 * sendNoAck() and broadcast() do not wait and may be called from anywhere.
 *
 * =============================================================================
 * USAGE
 * =============================================================================
 *
 *     Protocol& proto = Protocol::instance();
 *     proto.begin();
 *     proto.registerTransport(Transport::ESPNOW, espnowBroadcast, espnowUnicast);
 *     proto.setPeerLookup([](uint16_t uid, PeerRoute& out) {
 *         return DeviceDirectory::instance().route(uid, out);
 *     });
 *     proto.setCommandHandler(onCommand);
 *
 *     // From a radio RX callback:
 *     proto.ingest(data, len, Transport::ESPNOW, src_mac);
 *
 *     // From an application task:
 *     uint8_t pct = 65;
 *     proto.send(0x0042, DeviceType::LIGHT,
 *                static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), &pct, 1);
 *
 * =============================================================================
 */

#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <cstdint>
#include <cstddef>
#include <functional>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "protocol_packet.h"
#include "protocol_types.h"

/* ─── Tunables ───────────────────────────────────────────────────────────── */

/** Per-transport ACK wait. Overridable at runtime via setAckTimeout(). */
#define PROTO_ACK_TIMEOUT_MS 3000

/** Hard cap on transports tried for one message, per the v2 design. */
#define PROTO_MAX_ATTEMPTS 5

/** Link-layer address width (MAC-48). */
#define PROTO_LINK_ADDR_LEN 6

/* ─── Routing ────────────────────────────────────────────────────────────── */

/**
 * @brief Everything the protocol needs to reach one peer.
 *
 * Filled in by the caller's PeerLookupFn, normally from the device registry.
 */
struct PeerRoute {
    uint16_t uid                 = UID_BROADCAST;
    uint8_t supported_transports = 0;  ///< TRANSPORT_MASK_* bits
    Transport default_transport  = Transport::ESPNOW;

    /**
     * Link-layer address for transports that unicast by MAC (ESP-NOW, BLE,
     * WiFi). UIDs are ours; radios still need a hardware address, which the
     * registry learns from the link address on the first frame a peer sends.
     */
    uint8_t link_addr[PROTO_LINK_ADDR_LEN] = {0};
    bool link_addr_valid                   = false;
};

/** Resolve a UID to a route. Return false if the UID is unknown. */
using PeerLookupFn = std::function<bool(uint16_t uid, PeerRoute& out)>;

/* ─── Transport hooks ────────────────────────────────────────────────────── */

/** Send @p data to every listener on this transport. */
using TransportBroadcastFn = std::function<esp_err_t(const uint8_t* data, size_t len)>;

/** Send @p data to one peer. @p link_addr may be nullptr if unknown. */
using TransportUnicastFn =
        std::function<esp_err_t(const uint8_t* link_addr, const uint8_t* data, size_t len)>;

/* ─── Application hooks ──────────────────────────────────────────────────── */

/**
 * @brief A command or query arrived for us.
 *
 * Return an AckStatus; the protocol sends the ACK. Return AckStatus::OK only
 * once the action has actually been applied — the sender treats an OK as
 * "done", not "received".
 */
using CommandHandlerFn =
        std::function<AckStatus(uint16_t src_uid, DeviceType type, uint8_t function_code,
                                const uint8_t* params, uint8_t len)>;

/** A state report arrived (solicited or not). */
using StateHandlerFn = std::function<void(uint16_t src_uid, DeviceType type, uint8_t function_code,
                                          const uint8_t* params, uint8_t len)>;

/** An unpaired (or rebooting) device announced itself. */
using AnnounceHandlerFn =
        std::function<void(const AnnouncementPacket& pkt, Transport via, const uint8_t* link_addr)>;

/** A heartbeat arrived. */
using HeartbeatHandlerFn = std::function<void(const HeartbeatPacket& pkt, Transport via)>;

/** A room controller pushed its device inventory. */
using DeviceListHandlerFn = std::function<void(const DeviceListPacket& pkt, Transport via)>;

/**
 * @brief A valid message addressed to a *different* device arrived.
 *
 * Shared media mean a room controller physically hears traffic aimed at the
 * devices it owns. Returning true claims the frame — typically by forwarding
 * it on to a local device — and suppresses the "not for us" drop. Returning
 * false lets it be dropped as normal. Leave unset on leaf devices.
 */
using ForeignMessageFn =
        std::function<bool(const MessagePacket& pkt, Transport via, const uint8_t* link_addr)>;

/**
 * @brief A valid ACK addressed to a *different* device arrived.
 *
 * The other half of relaying. When a room controller forwards a command to one
 * of its devices, the device ACKs the original sender — whose UID is still in
 * the frame — not the relay. If the main controller could hear that ACK
 * directly it would not have needed the relay in the first place, so the room
 * controller has to catch it and pass it on.
 *
 * Return true to claim the frame. Leave unset on leaf devices.
 */
using ForeignAckFn =
        std::function<bool(const AckPacket& pkt, Transport via, const uint8_t* link_addr)>;

/** An ACK arrived for something we sent. Fires *after* send() unblocks. */
using AckHandlerFn = std::function<void(uint16_t src_uid, uint8_t seq_id, AckStatus status)>;

/**
 * @brief A peer was heard from on @p via at @p link_addr.
 *
 * The registry uses this to learn and refresh uid -> MAC bindings without the
 * protocol having to know what a registry is.
 */
using PeerSeenFn = std::function<void(uint16_t uid, Transport via, const uint8_t* link_addr)>;

/* ─── Protocol ───────────────────────────────────────────────────────────── */

class Protocol {
public:
    static Protocol& instance();

    Protocol(const Protocol&)            = delete;
    Protocol& operator=(const Protocol&) = delete;

    /* ─── Setup ────────────────────────────────────────────────────────── */

    /**
     * @brief Allocate synchronisation primitives.
     *
     * DeviceIdentity::begin() must have run first — the protocol reads this
     * device's UID and type from it on every send.
     */
    esp_err_t begin();

    /** @brief Release resources. Safe to call on a protocol that never began. */
    void end();

    /**
     * @brief Register a transport's send hooks.
     *
     * @param t             Which transport.
     * @param broadcast_fn  Required. Used for broadcasts and as the unicast
     *                      fallback when a peer's link address is unknown.
     * @param unicast_fn    Optional. Preferred when the link address is known.
     */
    void registerTransport(Transport t, TransportBroadcastFn broadcast_fn,
                           TransportUnicastFn unicast_fn = nullptr);

    /**
     * @brief Mark a transport up or down at runtime.
     *
     * A registered-but-down transport is skipped by the fallback chain
     * without burning one of its PROTO_MAX_ATTEMPTS slots. Use this when WiFi
     * drops or a LoRa module fails to init, rather than unregistering.
     */
    void setTransportAvailable(Transport t, bool available);

    /** True if @p t is registered and currently up. */
    bool transportReady(Transport t) const;

    /** @brief Supply UID -> route resolution. Required before send(). */
    void setPeerLookup(PeerLookupFn fn);

    /** @brief Per-transport ACK wait, in milliseconds. Default 3000. */
    void setAckTimeout(uint32_t ms);
    uint32_t ackTimeout() const { return _ack_timeout_ms; }

    /* ─── Send ─────────────────────────────────────────────────────────── */

    /**
     * @brief Send a command and wait for its ACK, falling back across
     *        transports until one works.
     *
     * BLOCKS. See the threading note at the top of this header.
     *
     * @param dst_uid   Target device. Must not be UID_BROADCAST.
     * @param type      Target's DeviceType, used by the receiver to reject
     *                  commands aimed at the wrong kind of device.
     * @param function_code  An Fn* value valid for @p type.
     * @param params    Payload, or nullptr.
     * @param len       0..PROTO_PARAM_MAX.
     * @param out_status Receives the peer's AckStatus. May be nullptr.
     *
     * @retval ESP_OK                 ACK received with status OK.
     * @retval ESP_FAIL               ACK received reporting a failure;
     *                                inspect @p out_status.
     * @retval ESP_ERR_TIMEOUT        Every viable transport was tried and
     *                                none produced an ACK.
     * @retval ESP_ERR_NOT_FOUND      No route for @p dst_uid.
     * @retval ESP_ERR_INVALID_ARG    Broadcast UID, or @p len too large.
     * @retval ESP_ERR_INVALID_STATE  begin() not called, or no peer lookup.
     */
    esp_err_t send(uint16_t dst_uid, DeviceType type, uint8_t function_code,
                   const uint8_t* params = nullptr, uint8_t len = 0,
                   AckStatus* out_status = nullptr);

    /**
     * @brief Send without waiting for an ACK. Never blocks.
     *
     * Uses the peer's default transport only — no fallback, since fallback is
     * driven by ACK timeouts. For state reports and other traffic where a
     * dropped frame is cheaper than a stalled task.
     */
    esp_err_t sendNoAck(uint16_t dst_uid, DeviceType type, uint8_t function_code,
                        const uint8_t* params = nullptr, uint8_t len = 0);

    /**
     * @brief Broadcast on every ready transport. Never blocks, never ACKed.
     *
     * @return ESP_OK if at least one transport accepted the frame.
     */
    esp_err_t broadcast(DeviceType type, uint8_t function_code, const uint8_t* params = nullptr,
                        uint8_t len = 0);

    /**
     * @brief Reply to a QUERY_STATE with FnCommon::STATE_RESPONSE.
     *
     * Fire-and-forget: the querier is already waiting on its own timeout, and
     * ACKing a reply would just double the traffic.
     */
    esp_err_t sendStateResponse(uint16_t dst_uid, const uint8_t* state, uint8_t len);

    /** @brief Broadcast this device's AnnouncementPacket on every transport. */
    esp_err_t sendAnnouncement();

    /**
     * @brief Broadcast a caller-built AnnouncementPacket.
     *
     * sendAnnouncement() fills the packet from DeviceIdentity, which has no
     * knowledge of the pairing nonce. The pairing agent owns that nonce, so it
     * builds its own frame and sends it through here.
     */
    esp_err_t sendAnnouncementFrame(const AnnouncementPacket& pkt);

    /**
     * @brief Send a HeartbeatPacket.
     *
     * @param dst_uid  Usually the room or main controller. UID_BROADCAST
     *                 broadcasts, which is what an unpaired device does.
     */
    esp_err_t sendHeartbeat(uint16_t dst_uid, uint8_t status_flags, const uint8_t* status,
                            uint8_t len);

    /** @brief Send a fragment of a room controller's device inventory. */
    esp_err_t sendDeviceList(uint16_t dst_uid, const DeviceListEntry* entries, uint8_t count,
                             uint8_t total, uint8_t frag_index);

    /**
     * @brief Transmit a caller-built ACK verbatim.
     *
     * For relaying. A room controller passing a device's reply back to the
     * main controller must preserve the device's src_uid: the main matches
     * ACKs on the peer it addressed, so rewriting the source would leave every
     * relayed command unmatched and timing out.
     *
     * @param pkt      Fully-formed ACK. Sent unchanged.
     * @param route_to UID used only to pick a transport and link address.
     */
    esp_err_t sendAckFrame(const AckPacket& pkt, uint16_t route_to);

    /* ─── Receive ──────────────────────────────────────────────────────── */

    /**
     * @brief Feed one raw frame in from a transport.
     *
     * Validates, dispatches, and auto-ACKs commands addressed to us. Safe to
     * call from a radio RX callback: it never blocks on the ACK path.
     *
     * @param data       Raw bytes.
     * @param len        Byte count.
     * @param via        Which transport delivered it.
     * @param link_addr  Sender's MAC, or nullptr if the transport has none.
     *
     * @retval ESP_OK                Frame handled.
     * @retval ESP_ERR_INVALID_CRC   Failed protoInspect(); frame dropped.
     * @retval ESP_ERR_NOT_FOUND     Valid frame, but addressed to someone else.
     */
    esp_err_t ingest(const uint8_t* data, size_t len, Transport via,
                     const uint8_t* link_addr = nullptr);

    /* ─── Handlers ─────────────────────────────────────────────────────── */

    void setCommandHandler(CommandHandlerFn fn);
    void setStateHandler(StateHandlerFn fn);
    void setAnnounceHandler(AnnounceHandlerFn fn);
    void setHeartbeatHandler(HeartbeatHandlerFn fn);
    void setDeviceListHandler(DeviceListHandlerFn fn);
    void setAckHandler(AckHandlerFn fn);
    void setPeerSeenCallback(PeerSeenFn fn);

    /** @brief Claim messages addressed to other devices. Room controllers only. */
    void setForeignMessageHandler(ForeignMessageFn fn);

    /** @brief Claim ACKs addressed to other devices. Room controllers only. */
    void setForeignAckHandler(ForeignAckFn fn);

    /* ─── Diagnostics ──────────────────────────────────────────────────── */

    /** Counters since begin(). Cheap to read; useful on a debug dashboard. */
    struct Stats {
        uint32_t tx_messages   = 0;
        uint32_t tx_broadcasts = 0;
        uint32_t tx_retries    = 0;  ///< Fallback attempts beyond the first
        uint32_t rx_frames     = 0;
        uint32_t rx_dropped    = 0;  ///< Failed validation or not for us
        uint32_t ack_ok        = 0;
        uint32_t ack_fail      = 0;
        uint32_t ack_timeout   = 0;
    };
    const Stats& stats() const { return _stats; }
    void resetStats();

    /** @brief Log a decoded frame at DEBUG level. */
    static void logFrame(const char* prefix, const uint8_t* data, size_t len);

private:
    Protocol() = default;
    ~Protocol();

    /** One registered transport. */
    struct TransportSlot {
        TransportBroadcastFn broadcast;
        TransportUnicastFn unicast;
        bool registered = false;
        bool available  = false;
    };

    /* Internals */
    uint8_t nextSeq();
    esp_err_t emit(Transport t, const PeerRoute& route, const uint8_t* data, size_t len);
    esp_err_t emitBroadcast(const uint8_t* data, size_t len);
    esp_err_t attempt(Transport t, const PeerRoute& route, const uint8_t* frame, size_t len,
                      uint8_t seq, AckStatus* out_status);
    void handleMessage(const MessagePacket& pkt, Transport via, const uint8_t* link_addr);
    void handleAck(const AckPacket& pkt);
    void replyAck(uint16_t dst_uid, uint8_t seq_id, AckStatus status, Transport via,
                  const uint8_t* link_addr);

    TransportSlot _transports[static_cast<size_t>(Transport::COUNT)];

    PeerLookupFn _peer_lookup;
    CommandHandlerFn _on_command;
    StateHandlerFn _on_state;
    AnnounceHandlerFn _on_announce;
    HeartbeatHandlerFn _on_heartbeat;
    DeviceListHandlerFn _on_device_list;
    AckHandlerFn _on_ack;
    PeerSeenFn _on_peer_seen;
    ForeignMessageFn _on_foreign;
    ForeignAckFn _on_foreign_ack;

    /* Exactly one unicast may be outstanding; _send_mutex enforces that. */
    SemaphoreHandle_t _send_mutex = nullptr;
    SemaphoreHandle_t _ack_signal = nullptr;

    volatile uint8_t _pending_seq    = 0;
    volatile uint16_t _pending_uid   = UID_BROADCAST;
    volatile bool _pending_active    = false;
    volatile uint8_t _pending_status = 0;

    uint8_t _seq_counter     = 0;
    uint32_t _ack_timeout_ms = PROTO_ACK_TIMEOUT_MS;
    bool _ready              = false;
    Stats _stats;
};

#endif /* PROTOCOL_H */
