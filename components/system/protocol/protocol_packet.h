/*
 * =============================================================================
 * FILE:        protocol_packet.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x) + host unit tests
 * =============================================================================
 *
 * Protocol v2 — wire formats and (de)serialisation helpers.
 *
 * Header-only and free of ESP-IDF dependencies so the host test suite can
 * link it directly. Every multi-byte field is little-endian *on the wire*
 * regardless of host byte order: the accessors below assemble bytes by hand
 * rather than casting, so a big-endian test host produces identical frames.
 *
 * =============================================================================
 * FRAME LAYOUTS
 * =============================================================================
 *
 * Every frame opens with the same 4-byte preamble, which is what lets a
 * receiver dispatch without guessing:
 *
 *     [0] 0xAA   [1] 0x55   [2] PacketType   [3] PROTO_VERSION
 *
 * MessagePacket — 22 bytes
 *     0-1  magic          8     device_type
 *     2    packet_type    9     function_code
 *     3    version        10    seq_id
 *     4-5  src_uid        11    param_len   (0..10)
 *     6-7  dst_uid        12-21 params[10]
 *
 *     params begins at offset 12, which is 4-byte aligned, so a float32 at
 *     params[0] or params[4] is naturally aligned once the frame itself is.
 *     Use the putF32/getF32 helpers anyway — they memcpy, so they stay correct
 *     even when a driver hands you an unaligned buffer.
 *
 * AckPacket — 12 bytes
 *     0-3  preamble       8     seq_id being acknowledged
 *     4-5  src_uid        9     status (AckStatus)
 *     6-7  dst_uid        10-11 reserved
 *
 * AnnouncementPacket — 24 bytes
 *     0-3   preamble      11    state_flags
 *     4-5   uid (0 = unpaired)  12    capabilities
 *     6     device_type   13    max_param_len
 *     7     supported_transports
 *     8-9   fw_version    14-15 room_uid
 *     10    hw_revision   16-23 reserved[8]
 *
 * HeartbeatPacket — 22 bytes
 *     0-3  preamble       9     status_flags
 *     4-5  src_uid        10    seq_id
 *     6-7  dst_uid        11    status_len (0..10)
 *     8    device_type    12-21 status_data[10]
 *
 * DeviceListPacket — 10 + 4*n bytes (n <= 32)
 *     0-3  preamble       7     total_count (across all fragments)
 *     4-5  src_uid        8     frag_index
 *     6    entry_count    9     reserved
 *     10.. entries[]  { uid:2, device_type:1, transports:1 }
 *
 * =============================================================================
 */

#ifndef PROTOCOL_PACKET_H
#define PROTOCOL_PACKET_H

#include <cstdint>
#include <cstddef>
#include <cstring>

#include "protocol_types.h"

/* ─── Byte-order contract ────────────────────────────────────────────────── */
/*
 * The wire format is little-endian, and every target this firmware runs on —
 * Xtensa (ESP32/S3), RISC-V (C3/C6), plus x86-64 and arm64 test hosts — is
 * little-endian. The scalar struct fields below are therefore accessed
 * directly rather than through byte-assembly accessors, which keeps the
 * builders readable and lets the compiler emit single loads.
 *
 * Building on a big-endian host would silently emit byte-swapped frames, so
 * the assumption is asserted rather than assumed. If this ever fires, switch
 * the struct fields to uint8_t[2]/[4] and route them through the protoPutU16 /
 * protoGetU16 helpers below, which are byte-order independent.
 */
#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__)
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
              "Protocol v2 assumes a little-endian host; see the byte-order "
              "contract note in protocol_packet.h");
#endif

/* ─── Payload scalar accessors ───────────────────────────────────────────── */
/*
 * For values inside params[] / status_data[], which are raw byte arrays with
 * no declared type. Written as byte arithmetic rather than pointer casts so
 * they impose no alignment requirement: a radio driver may hand us a buffer
 * at any address without tripping an Xtensa unaligned-access exception.
 */

static inline void protoPutU16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}

static inline uint16_t protoGetU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

static inline void protoPutU32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

static inline uint32_t protoGetU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

/**
 * @brief Write an IEEE-754 binary32 to @p p in little-endian byte order.
 *
 * Sensor readings travel as float32 end to end — no fixed-point scaling
 * anywhere in the stack. See docs/protocol/PROTOCOL-V2.md for the rationale.
 */
static inline void protoPutF32(uint8_t* p, float v) {
    uint32_t bits;
    static_assert(sizeof(bits) == sizeof(v), "float must be 32-bit");
    std::memcpy(&bits, &v, sizeof(bits));
    protoPutU32(p, bits);
}

/** @brief Read an IEEE-754 binary32 written by protoPutF32(). */
static inline float protoGetF32(const uint8_t* p) {
    const uint32_t bits = protoGetU32(p);
    float v;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

/* ─── MessagePacket ──────────────────────────────────────────────────────── */

/** Command, query or state report. The workhorse frame. */
struct __attribute__((packed)) MessagePacket {
    uint8_t magic[2];
    uint8_t packet_type;  ///< PacketType::MESSAGE
    uint8_t version;      ///< PROTO_VERSION
    uint16_t src_uid;
    uint16_t dst_uid;
    uint8_t device_type;    ///< DeviceType of the *target*
    uint8_t function_code;  ///< Fn* value for that type
    uint8_t seq_id;         ///< Matched by the ACK
    uint8_t param_len;      ///< 0..PROTO_PARAM_MAX
    uint8_t params[PROTO_PARAM_MAX];
};
static_assert(sizeof(MessagePacket) == 22, "MessagePacket must be 22 bytes");
static_assert(offsetof(MessagePacket, params) == 12,
              "params must stay 4-byte aligned for float32 reads");

/* ─── AckPacket ──────────────────────────────────────────────────────────── */

/** Acknowledgement. Sent for every unicast MessagePacket, never for broadcast. */
struct __attribute__((packed)) AckPacket {
    uint8_t magic[2];
    uint8_t packet_type;  ///< PacketType::ACK
    uint8_t version;
    uint16_t src_uid;
    uint16_t dst_uid;
    uint8_t seq_id;  ///< Echoes the message being acked
    uint8_t status;  ///< AckStatus
    uint8_t reserved[2];
};
static_assert(sizeof(AckPacket) == 12, "AckPacket must be 12 bytes");

/* ─── AnnouncementPacket ─────────────────────────────────────────────────── */

/** "I exist." Broadcast on power-up and while unpaired. */
struct __attribute__((packed)) AnnouncementPacket {
    uint8_t magic[2];
    uint8_t packet_type;  ///< PacketType::ANNOUNCE
    uint8_t version;
    uint16_t uid;  ///< UID_BROADCAST while unpaired
    uint8_t device_type;
    uint8_t supported_transports;  ///< TRANSPORT_MASK_* bitmask
    uint16_t fw_version;           ///< 0x0102 == 1.2
    uint8_t hw_revision;
    uint8_t state_flags;    ///< STATE_* bitmask
    uint8_t capabilities;   ///< Per-type feature bits
    uint8_t max_param_len;  ///< Largest param_len it accepts
    uint16_t room_uid;      ///< UID_NONE if unassigned

    /**
     * Random per-boot value identifying *this* device during pairing.
     *
     * PAIR_DEVICE has to be broadcast — an unpaired device has no UID to
     * unicast to, and not every transport exposes a link address to reply to.
     * Without a discriminator, two unpaired lights in range would both accept
     * the same UID and the network would have a duplicate from day one.
     *
     * The controller echoes this nonce back in the PAIR_DEVICE parameters,
     * and a device ignores any pairing command whose nonce is not its own.
     */
    uint32_t pair_nonce;

    /**
     * Install-code proof, when STATE_HAS_PROOF is set in state_flags.
     *
     * Four bytes of HMAC-SHA256 over the nonce and this device's identity,
     * keyed by the house's install code. Proves the sender knows the code
     * without ever putting the code on the air. Zero and ignored when the flag
     * is clear. See components/system/pairing/install_code.h.
     */
    uint8_t reserved[4];
};
static_assert(sizeof(AnnouncementPacket) == 24, "AnnouncementPacket must be 24 bytes");

/* ─── HeartbeatPacket ────────────────────────────────────────────────────── */

/** Periodic status. Suppressed after 5 identical beats — see heartbeat.h. */
struct __attribute__((packed)) HeartbeatPacket {
    uint8_t magic[2];
    uint8_t packet_type;  ///< PacketType::HEARTBEAT
    uint8_t version;
    uint16_t src_uid;
    uint16_t dst_uid;
    uint8_t device_type;
    uint8_t status_flags;  ///< STATE_* bitmask
    uint8_t seq_id;
    uint8_t status_len;                    ///< 0..PROTO_PARAM_MAX
    uint8_t status_data[PROTO_PARAM_MAX];  ///< Same layout as STATE_RESPONSE
};
static_assert(sizeof(HeartbeatPacket) == 22, "HeartbeatPacket must be 22 bytes");
static_assert(offsetof(HeartbeatPacket, status_data) == 12,
              "status_data must stay 4-byte aligned for float32 reads");

/* ─── DeviceListPacket ───────────────────────────────────────────────────── */

/** Max entries carried in one DEVICE_LIST fragment. 10 + 32*4 = 138 bytes. */
#define DEVICE_LIST_ENTRIES_MAX 32

/** One device in a room controller's inventory. */
struct __attribute__((packed)) DeviceListEntry {
    uint16_t uid;
    uint8_t device_type;
    uint8_t supported_transports;
};
static_assert(sizeof(DeviceListEntry) == 4, "DeviceListEntry must be 4 bytes");

/**
 * Room controller -> main controller inventory push.
 *
 * Fragmented when a room holds more than DEVICE_LIST_ENTRIES_MAX devices:
 * @c total_count is the full inventory size, @c entry_count is how many are
 * in this frame, and @c frag_index counts fragments from zero.
 */
struct __attribute__((packed)) DeviceListPacket {
    uint8_t magic[2];
    uint8_t packet_type;  ///< PacketType::DEVICE_LIST
    uint8_t version;
    uint16_t src_uid;     ///< The room controller
    uint8_t entry_count;  ///< Entries in this fragment
    uint8_t total_count;  ///< Entries across all fragments
    uint8_t frag_index;
    uint8_t reserved;
    DeviceListEntry entries[DEVICE_LIST_ENTRIES_MAX];
};
static_assert(sizeof(DeviceListPacket) == 10 + 4 * DEVICE_LIST_ENTRIES_MAX,
              "DeviceListPacket layout drifted");

/** Bytes actually on the wire for a DeviceListPacket carrying @p n entries. */
static inline size_t deviceListWireSize(uint8_t n) {
    return 10u + 4u * static_cast<size_t>(n);
}

/** Largest frame this protocol emits. Sizes every receive buffer. */
#define PROTO_FRAME_MAX sizeof(DeviceListPacket)

/* ─── Preamble helpers ───────────────────────────────────────────────────── */

/** @brief Stamp magic, packet type and version onto a frame. */
static inline void protoWritePreamble(uint8_t* p, PacketType type) {
    p[0] = PROTO_MAGIC_0;
    p[1] = PROTO_MAGIC_1;
    p[2] = static_cast<uint8_t>(type);
    p[3] = PROTO_VERSION;
}

/** Why a frame was rejected. Returned by protoInspect(). */
enum class ProtoParse : uint8_t {
    OK              = 0,
    TOO_SHORT       = 1,  ///< Fewer than 4 bytes; no preamble to read
    BAD_MAGIC       = 2,
    BAD_VERSION     = 3,  ///< Sender is running a different protocol major
    UNKNOWN_TYPE    = 4,
    LENGTH_MISMATCH = 5,  ///< Declared type does not match the byte count
};

/**
 * @brief Validate a raw frame and report what it is.
 *
 * Does not copy or mutate anything. Call before casting @p data to one of the
 * packet structs; a successful return guarantees @p len is large enough for
 * the struct that @p out_type names.
 *
 * @param data      Raw bytes from a transport.
 * @param len       Bytes available at @p data.
 * @param out_type  Receives the decoded PacketType on success. May be null.
 * @return ProtoParse::OK, or the reason the frame was rejected.
 */
static inline ProtoParse protoInspect(const uint8_t* data, size_t len, PacketType* out_type) {
    if (data == nullptr || len < 4) {
        return ProtoParse::TOO_SHORT;
    }
    if (data[0] != PROTO_MAGIC_0 || data[1] != PROTO_MAGIC_1) {
        return ProtoParse::BAD_MAGIC;
    }
    if (data[3] != PROTO_VERSION) {
        return ProtoParse::BAD_VERSION;
    }

    const PacketType type = static_cast<PacketType>(data[2]);
    size_t need;
    switch (type) {
        case PacketType::MESSAGE:
            need = sizeof(MessagePacket);
            break;
        case PacketType::ACK:
            need = sizeof(AckPacket);
            break;
        case PacketType::ANNOUNCE:
            need = sizeof(AnnouncementPacket);
            break;
        case PacketType::HEARTBEAT:
            need = sizeof(HeartbeatPacket);
            break;
        case PacketType::DEVICE_LIST:
            /* Variable length: header first, then entries. */
            if (len < 10) {
                return ProtoParse::LENGTH_MISMATCH;
            }
            if (data[6] > DEVICE_LIST_ENTRIES_MAX) {
                return ProtoParse::LENGTH_MISMATCH;
            }
            need = deviceListWireSize(data[6]);
            break;
        default:
            return ProtoParse::UNKNOWN_TYPE;
    }
    if (len < need) {
        return ProtoParse::LENGTH_MISMATCH;
    }
    if (out_type != nullptr) {
        *out_type = type;
    }
    return ProtoParse::OK;
}

/** Human-readable name for a ProtoParse result. Never returns nullptr. */
const char* protoParseName(ProtoParse r);

/* ─── Builders ───────────────────────────────────────────────────────────── */

/**
 * @brief Populate a MessagePacket. Clamps @p len and zero-fills the tail.
 *
 * @return false if @p len exceeds PROTO_PARAM_MAX (packet left untouched).
 */
static inline bool protoBuildMessage(MessagePacket& pkt, uint16_t src_uid, uint16_t dst_uid,
                                     DeviceType device_type, uint8_t function_code, uint8_t seq_id,
                                     const uint8_t* params, uint8_t len) {
    if (len > PROTO_PARAM_MAX) {
        return false;
    }
    std::memset(&pkt, 0, sizeof(pkt));
    protoWritePreamble(reinterpret_cast<uint8_t*>(&pkt), PacketType::MESSAGE);
    pkt.src_uid       = src_uid;
    pkt.dst_uid       = dst_uid;
    pkt.device_type   = static_cast<uint8_t>(device_type);
    pkt.function_code = function_code;
    pkt.seq_id        = seq_id;
    pkt.param_len     = len;
    if (params != nullptr && len > 0) {
        std::memcpy(pkt.params, params, len);
    }
    return true;
}

/** @brief Populate an AckPacket replying to @p seq_id. */
static inline void protoBuildAck(AckPacket& pkt, uint16_t src_uid, uint16_t dst_uid, uint8_t seq_id,
                                 AckStatus status) {
    std::memset(&pkt, 0, sizeof(pkt));
    protoWritePreamble(reinterpret_cast<uint8_t*>(&pkt), PacketType::ACK);
    pkt.src_uid = src_uid;
    pkt.dst_uid = dst_uid;
    pkt.seq_id  = seq_id;
    pkt.status  = static_cast<uint8_t>(status);
}

/** @brief Populate a HeartbeatPacket. @return false if @p len is too large. */
static inline bool protoBuildHeartbeat(HeartbeatPacket& pkt, uint16_t src_uid, uint16_t dst_uid,
                                       DeviceType device_type, uint8_t status_flags, uint8_t seq_id,
                                       const uint8_t* status, uint8_t len) {
    if (len > PROTO_PARAM_MAX) {
        return false;
    }
    std::memset(&pkt, 0, sizeof(pkt));
    protoWritePreamble(reinterpret_cast<uint8_t*>(&pkt), PacketType::HEARTBEAT);
    pkt.src_uid      = src_uid;
    pkt.dst_uid      = dst_uid;
    pkt.device_type  = static_cast<uint8_t>(device_type);
    pkt.status_flags = status_flags;
    pkt.seq_id       = seq_id;
    pkt.status_len   = len;
    if (status != nullptr && len > 0) {
        std::memcpy(pkt.status_data, status, len);
    }
    return true;
}

/** @brief Populate an AnnouncementPacket for this device. */
static inline void protoBuildAnnouncement(AnnouncementPacket& pkt, uint16_t uid,
                                          DeviceType device_type, uint8_t supported_transports,
                                          uint16_t fw_version, uint8_t hw_revision,
                                          uint8_t state_flags, uint8_t capabilities,
                                          uint16_t room_uid, uint32_t pair_nonce = 0,
                                          const uint8_t* pair_proof = nullptr) {
    std::memset(&pkt, 0, sizeof(pkt));
    protoWritePreamble(reinterpret_cast<uint8_t*>(&pkt), PacketType::ANNOUNCE);
    pkt.uid                  = uid;
    pkt.device_type          = static_cast<uint8_t>(device_type);
    pkt.supported_transports = supported_transports;
    pkt.fw_version           = fw_version;
    pkt.hw_revision          = hw_revision;
    pkt.state_flags          = state_flags;
    pkt.capabilities         = capabilities;
    pkt.max_param_len        = PROTO_PARAM_MAX;
    pkt.room_uid             = room_uid;
    pkt.pair_nonce           = pair_nonce;

    /*
     * The install-code proof rides in the reserved bytes rather than in a new
     * field. Widening the packet would change its length, and protoInspect()
     * would then reject every announcement from an already-flashed device as
     * malformed — the whole fleet would have to be reflashed in lockstep to
     * gain a check that is optional by design.
     */
    if (pair_proof != nullptr) {
        std::memcpy(pkt.reserved, pair_proof, sizeof(pkt.reserved));
        pkt.state_flags |= STATE_HAS_PROOF;
    }
}

#endif /* PROTOCOL_PACKET_H */
