/**
 * Host-side Unity tests for protocol v2.
 *
 * Covers the wire format, the float32 sensor encoding, device identity
 * persistence, and — most importantly — the transport fallback chain, which
 * is the part with real branching logic and no way to observe it on hardware
 * without five radios and a lot of patience.
 *
 * HOW THE FALLBACK TESTS WORK
 * ---------------------------
 * Each fake transport is scripted as either SILENT or ACKING. An ACKING
 * transport's send function synchronously feeds a matching AckPacket back
 * through Protocol::ingest(), which sets the binary-semaphore token that
 * send() is about to wait on. A SILENT transport does nothing, the token
 * stays clear, the take fails, and the chain advances — the same sequence a
 * real 3-second timeout produces, minus the three seconds.
 */
#include <cstring>
#include <string>
#include <vector>

#include "unity.h"

#include "config_store.h"
#include "device_identity.h"
#include "protocol.h"
#include "protocol_packet.h"
#include "protocol_types.h"
#include "secure_channel.h"

/* ─── Test fixture ───────────────────────────────────────────────────────── */

static constexpr uint16_t SELF_UID = 0x0001;   /* we are the main controller */
static constexpr uint16_t PEER_UID = 0x0142;   /* a light */

/** What a scripted transport does when the protocol hands it a frame. */
enum class Script { SILENT, ACK_OK, ACK_FAIL, TX_ERROR };

struct TransportLog {
    Script  script     = Script::SILENT;
    int     sends      = 0;
    bool    last_was_unicast = false;
    uint8_t last_frame[PROTO_FRAME_MAX] = {0};
    size_t  last_len   = 0;
};

static TransportLog g_tx[static_cast<size_t>(Transport::COUNT)];

/* Handler observations. */
static int        g_cmd_calls;
static uint16_t   g_cmd_src;
static DeviceType g_cmd_type;
static uint8_t    g_cmd_fn;
static uint8_t    g_cmd_params[PROTO_PARAM_MAX];
static uint8_t    g_cmd_len;
static AckStatus  g_cmd_result;

static int      g_state_calls;
static uint8_t  g_state_fn;
static float    g_state_temp;
static float    g_state_hum;

static int      g_announce_calls;
static uint16_t g_announce_uid;

static int      g_foreign_calls;
static bool     g_foreign_claims;

static int      g_peer_seen_calls;
static Transport g_peer_seen_via;

/** Route handed back by the peer lookup; tests tweak it per case. */
static PeerRoute g_route;
static bool      g_route_known;

/**
 * @brief Feed an ACK for whatever the protocol just transmitted.
 *
 * Reads the seq_id straight out of the frame under test, so it stays correct
 * as the sequence counter advances across tests.
 */
static void injectAck(const uint8_t* frame, size_t len, Transport via,
                      AckStatus status) {
    if (len < sizeof(MessagePacket)) {
        return;
    }
    MessagePacket sent;
    std::memcpy(&sent, frame, sizeof(sent));

    AckPacket ack;
    protoBuildAck(ack, sent.dst_uid, sent.src_uid, sent.seq_id, status);
    Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&ack),
                                sizeof(ack), via, nullptr);
}

/** Record the frame, then act out this transport's script. */
static esp_err_t transportSend(Transport t, bool unicast,
                               const uint8_t* data, size_t len) {
    TransportLog& log = g_tx[static_cast<size_t>(t)];
    log.sends++;
    log.last_was_unicast = unicast;
    log.last_len = (len < PROTO_FRAME_MAX) ? len : PROTO_FRAME_MAX;
    std::memcpy(log.last_frame, data, log.last_len);

    switch (log.script) {
        case Script::TX_ERROR: return ESP_FAIL;
        case Script::ACK_OK:   injectAck(data, len, t, AckStatus::OK);   break;
        case Script::ACK_FAIL: injectAck(data, len, t, AckStatus::BUSY); break;
        case Script::SILENT:   break;
    }
    return ESP_OK;
}

static void registerAllTransports() {
    Protocol& p = Protocol::instance();
    for (uint8_t i = 0; i < static_cast<uint8_t>(Transport::COUNT); i++) {
        const Transport t = static_cast<Transport>(i);
        p.registerTransport(
            t,
            [t](const uint8_t* d, size_t l) { return transportSend(t, false, d, l); },
            [t](const uint8_t*, const uint8_t* d, size_t l) {
                return transportSend(t, true, d, l);
            });
    }
}

static void resetFixture() {
    for (auto& log : g_tx) {
        log = TransportLog{};
    }
    g_cmd_calls = 0;  g_cmd_src = 0;  g_cmd_type = DeviceType::UNKNOWN;
    g_cmd_fn = 0;     g_cmd_len = 0;  g_cmd_result = AckStatus::OK;
    std::memset(g_cmd_params, 0, sizeof(g_cmd_params));

    g_state_calls = 0;  g_state_fn = 0;  g_state_temp = 0;  g_state_hum = 0;
    g_announce_calls = 0;  g_announce_uid = 0;
    g_foreign_calls = 0;   g_foreign_claims = false;
    g_peer_seen_calls = 0; g_peer_seen_via = Transport::COUNT;

    g_route = PeerRoute{};
    g_route.uid                  = PEER_UID;
    g_route.supported_transports = 0;                  /* unknown == try all */
    g_route.default_transport    = Transport::ESPNOW;
    g_route.link_addr_valid      = false;
    g_route_known                = true;

    Protocol::instance().resetStats();

    for (uint8_t i = 0; i < static_cast<uint8_t>(Transport::COUNT); i++) {
        Protocol::instance().setTransportAvailable(static_cast<Transport>(i), true);
    }
}

void setUp(void) { resetFixture(); }
void tearDown(void) {}

/** One-time wiring; the protocol and identity are singletons. */
static void bootOnce() {
    static bool booted = false;
    if (booted) {
        return;
    }
    booted = true;

    test_config_reset();
    ConfigStore::instance().begin();

    DeviceIdentity& me = DeviceIdentity::instance();
    me.begin(DeviceType::MAIN_CONTROLLER, 0x0200, 1);
    me.setUid(SELF_UID);
    me.setSupportedTransports(TRANSPORT_MASK_ESPNOW | TRANSPORT_MASK_BLE |
                              TRANSPORT_MASK_WIFI | TRANSPORT_MASK_LORA |
                              TRANSPORT_MASK_ZIGBEE);

    Protocol& p = Protocol::instance();
    p.begin();
    registerAllTransports();

    p.setPeerLookup([](uint16_t uid, PeerRoute& out) {
        if (!g_route_known || uid != PEER_UID) {
            return false;
        }
        out = g_route;
        return true;
    });

    p.setCommandHandler([](uint16_t src, DeviceType type, uint8_t fn,
                           const uint8_t* params, uint8_t len) {
        g_cmd_calls++;
        g_cmd_src = src; g_cmd_type = type; g_cmd_fn = fn; g_cmd_len = len;
        if (params != nullptr && len > 0) {
            std::memcpy(g_cmd_params, params, len);
        }
        return g_cmd_result;
    });

    p.setStateHandler([](uint16_t, DeviceType, uint8_t fn,
                         const uint8_t* params, uint8_t len) {
        g_state_calls++;
        g_state_fn = fn;
        if (len >= 8) {
            g_state_temp = protoGetF32(params + 0);
            g_state_hum  = protoGetF32(params + 4);
        }
    });

    p.setAnnounceHandler([](const AnnouncementPacket& pkt, Transport, const uint8_t*) {
        g_announce_calls++;
        g_announce_uid = pkt.uid;
    });

    p.setForeignMessageHandler([](const MessagePacket&, Transport, const uint8_t*) {
        g_foreign_calls++;
        return g_foreign_claims;
    });

    p.setPeerSeenCallback([](uint16_t, Transport via, const uint8_t*) {
        g_peer_seen_calls++;
        g_peer_seen_via = via;
    });
}

/* ─── Wire format ────────────────────────────────────────────────────────── */

static void test_packet_sizes_are_pinned(void) {
    /* These are the wire contract. Changing one breaks every deployed node,
     * so they are asserted here as well as in the header's static_asserts. */
    TEST_ASSERT_EQUAL_UINT32(22, sizeof(MessagePacket));
    TEST_ASSERT_EQUAL_UINT32(12, sizeof(AckPacket));
    TEST_ASSERT_EQUAL_UINT32(24, sizeof(AnnouncementPacket));
    TEST_ASSERT_EQUAL_UINT32(22, sizeof(HeartbeatPacket));
    TEST_ASSERT_EQUAL_UINT32(4,  sizeof(DeviceListEntry));
}

static void test_message_wire_layout(void) {
    MessagePacket m;
    const uint8_t pct = 65;
    TEST_ASSERT_TRUE(protoBuildMessage(m, 0x0001, 0x0042, DeviceType::LIGHT,
                                       static_cast<uint8_t>(FnLight::SET_BRIGHTNESS),
                                       0x2A, &pct, 1));
    const uint8_t* w = reinterpret_cast<const uint8_t*>(&m);

    TEST_ASSERT_EQUAL_UINT8(0xAA, w[0]);
    TEST_ASSERT_EQUAL_UINT8(0x55, w[1]);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(PacketType::MESSAGE), w[2]);
    TEST_ASSERT_EQUAL_UINT8(PROTO_VERSION, w[3]);
    TEST_ASSERT_EQUAL_UINT8(0x01, w[4]);   /* src_uid little-endian */
    TEST_ASSERT_EQUAL_UINT8(0x00, w[5]);
    TEST_ASSERT_EQUAL_UINT8(0x42, w[6]);   /* dst_uid little-endian */
    TEST_ASSERT_EQUAL_UINT8(0x00, w[7]);
    TEST_ASSERT_EQUAL_UINT8(0x01, w[8]);   /* DeviceType::LIGHT */
    TEST_ASSERT_EQUAL_UINT8(0x03, w[9]);   /* FnLight::SET_BRIGHTNESS */
    TEST_ASSERT_EQUAL_UINT8(0x2A, w[10]);  /* seq */
    TEST_ASSERT_EQUAL_UINT8(0x01, w[11]);  /* param_len */
    TEST_ASSERT_EQUAL_UINT8(65,   w[12]);  /* params[0] */
}

static void test_float32_sensor_round_trip(void) {
    /* The reason params is 10 bytes: temperature and humidity as full
     * float32, with no fixed-point scaling anywhere on the wire. */
    uint8_t p[8];
    protoPutF32(p + 0, 23.5f);
    protoPutF32(p + 4, 61.25f);

    MessagePacket m;
    TEST_ASSERT_TRUE(protoBuildMessage(m, 0x0200, 0x0001, DeviceType::SENSOR,
                                       static_cast<uint8_t>(FnSensor::REPORT_CLIMATE),
                                       7, p, 8));
    TEST_ASSERT_EQUAL_FLOAT(23.5f,  protoGetF32(m.params + 0));
    TEST_ASSERT_EQUAL_FLOAT(61.25f, protoGetF32(m.params + 4));

    /* Negative and fractional values must survive too — a scaled-integer
     * encoding is exactly where those used to go wrong. */
    protoPutF32(p, -17.75f);
    TEST_ASSERT_EQUAL_FLOAT(-17.75f, protoGetF32(p));
}

static void test_inspect_rejects_bad_frames(void) {
    MessagePacket m;
    const uint8_t v = 1;
    protoBuildMessage(m, 1, 2, DeviceType::LIGHT, 1, 1, &v, 1);
    uint8_t buf[sizeof(MessagePacket)];
    PacketType type;

    std::memcpy(buf, &m, sizeof(buf));
    TEST_ASSERT_EQUAL_INT((int)ProtoParse::OK, (int)protoInspect(buf, sizeof(buf), &type));

    std::memcpy(buf, &m, sizeof(buf)); buf[0] = 0x00;
    TEST_ASSERT_EQUAL_INT((int)ProtoParse::BAD_MAGIC, (int)protoInspect(buf, sizeof(buf), &type));

    std::memcpy(buf, &m, sizeof(buf)); buf[3] = 0x01;
    TEST_ASSERT_EQUAL_INT((int)ProtoParse::BAD_VERSION, (int)protoInspect(buf, sizeof(buf), &type));

    std::memcpy(buf, &m, sizeof(buf)); buf[2] = 0x7F;
    TEST_ASSERT_EQUAL_INT((int)ProtoParse::UNKNOWN_TYPE, (int)protoInspect(buf, sizeof(buf), &type));

    std::memcpy(buf, &m, sizeof(buf));
    TEST_ASSERT_EQUAL_INT((int)ProtoParse::LENGTH_MISMATCH,
                          (int)protoInspect(buf, sizeof(buf) - 1, &type));
    TEST_ASSERT_EQUAL_INT((int)ProtoParse::TOO_SHORT, (int)protoInspect(buf, 3, &type));
    TEST_ASSERT_EQUAL_INT((int)ProtoParse::TOO_SHORT, (int)protoInspect(nullptr, 22, &type));
}

static void test_oversized_params_rejected(void) {
    MessagePacket m;
    uint8_t big[PROTO_PARAM_MAX + 1] = {0};
    TEST_ASSERT_FALSE(protoBuildMessage(m, 1, 2, DeviceType::LIGHT, 1, 1,
                                        big, PROTO_PARAM_MAX + 1));
    TEST_ASSERT_TRUE(protoBuildMessage(m, 1, 2, DeviceType::LIGHT, 1, 1,
                                       big, PROTO_PARAM_MAX));
}

static void test_device_list_variable_length(void) {
    DeviceListPacket dl;
    std::memset(&dl, 0, sizeof(dl));
    protoWritePreamble(reinterpret_cast<uint8_t*>(&dl), PacketType::DEVICE_LIST);
    dl.src_uid = 0x0100;
    dl.entry_count = 3;
    dl.total_count = 3;

    PacketType type;
    const uint8_t* raw = reinterpret_cast<const uint8_t*>(&dl);
    TEST_ASSERT_EQUAL_INT((int)ProtoParse::OK,
                          (int)protoInspect(raw, deviceListWireSize(3), &type));
    TEST_ASSERT_EQUAL_INT((int)PacketType::DEVICE_LIST, (int)type);

    /* One byte short of the declared entry count must be rejected, not
     * silently read past the end of the buffer. */
    TEST_ASSERT_EQUAL_INT((int)ProtoParse::LENGTH_MISMATCH,
                          (int)protoInspect(raw, deviceListWireSize(3) - 1, &type));

    /* An entry_count beyond the array bound is a malformed frame. */
    dl.entry_count = DEVICE_LIST_ENTRIES_MAX + 1;
    TEST_ASSERT_EQUAL_INT((int)ProtoParse::LENGTH_MISMATCH,
                          (int)protoInspect(raw, sizeof(dl), &type));
}

/* ─── Identity ───────────────────────────────────────────────────────────── */

static void test_identity_uid_rules(void) {
    DeviceIdentity& me = DeviceIdentity::instance();
    TEST_ASSERT_TRUE(me.isPaired());
    TEST_ASSERT_EQUAL_UINT16(SELF_UID, me.uid());

    /* Reserved UIDs must be refused: accepting 0x0000 would make the device
     * answer to every broadcast as though addressed personally. */
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, me.setUid(UID_BROADCAST));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, me.setUid(UID_NONE));
    TEST_ASSERT_EQUAL_UINT16(SELF_UID, me.uid());
}

static void test_uid_helpers(void) {
    TEST_ASSERT_FALSE(uidIsAssignable(UID_BROADCAST));
    TEST_ASSERT_FALSE(uidIsAssignable(UID_NONE));
    TEST_ASSERT_TRUE(uidIsAssignable(0x0001));
    TEST_ASSERT_TRUE(uidIsAssignable(0xFFFE));

    TEST_ASSERT_TRUE(uidIsController(0x0001));
    TEST_ASSERT_TRUE(uidIsController(UID_CONTROLLER_LAST));
    TEST_ASSERT_FALSE(uidIsController(UID_DEVICE_FIRST));
    TEST_ASSERT_FALSE(uidIsController(UID_BROADCAST));
}

/* ─── Fallback chain ─────────────────────────────────────────────────────── */

static void test_default_transport_used_first_and_alone(void) {
    g_route.default_transport = Transport::ESPNOW;
    g_tx[(int)Transport::ESPNOW].script = Script::ACK_OK;

    const uint8_t pct = 65;
    TEST_ASSERT_EQUAL_INT(ESP_OK,
        Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::SET_BRIGHTNESS),
                                  &pct, 1));

    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::ESPNOW].sends);
    /* Nothing else may be touched once the first transport succeeds. */
    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::BLE].sends);
    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::WIFI].sends);
    TEST_ASSERT_EQUAL_UINT32(0, Protocol::instance().stats().tx_retries);
}

static void test_falls_back_when_default_is_silent(void) {
    g_route.default_transport = Transport::ESPNOW;
    g_tx[(int)Transport::ESPNOW].script = Script::SILENT;
    g_tx[(int)Transport::BLE].script    = Script::ACK_OK;

    TEST_ASSERT_EQUAL_INT(ESP_OK,
        Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::ON)));

    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::ESPNOW].sends);
    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::BLE].sends);
    /* Chain stops at the first success — WiFi and beyond stay untouched. */
    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::WIFI].sends);
    TEST_ASSERT_EQUAL_UINT32(1, Protocol::instance().stats().tx_retries);
}

static void test_default_transport_not_retried_in_the_walk(void) {
    /* WiFi is the default and silent. The chain then walks from ESP-NOW, and
     * must skip WiFi's slot rather than burning a second attempt on it. */
    g_route.default_transport = Transport::WIFI;
    g_tx[(int)Transport::WIFI].script   = Script::SILENT;
    g_tx[(int)Transport::ESPNOW].script = Script::SILENT;
    g_tx[(int)Transport::BLE].script    = Script::ACK_OK;

    TEST_ASSERT_EQUAL_INT(ESP_OK,
        Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::ON)));

    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::WIFI].sends);
    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::ESPNOW].sends);
    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::BLE].sends);
}

static void test_unsupported_transports_are_skipped(void) {
    /* Peer advertises ESP-NOW and LoRa only. BLE, WiFi and Zigbee must never
     * be attempted, however loudly they are registered and available. */
    g_route.supported_transports = TRANSPORT_MASK_ESPNOW | TRANSPORT_MASK_LORA;
    g_route.default_transport    = Transport::ESPNOW;
    g_tx[(int)Transport::ESPNOW].script = Script::SILENT;
    g_tx[(int)Transport::LORA].script   = Script::ACK_OK;

    TEST_ASSERT_EQUAL_INT(ESP_OK,
        Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::ON)));

    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::ESPNOW].sends);
    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::LORA].sends);
    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::BLE].sends);
    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::WIFI].sends);
    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::ZIGBEE].sends);
}

static void test_downed_transports_are_skipped(void) {
    g_route.default_transport = Transport::ESPNOW;
    g_tx[(int)Transport::ESPNOW].script = Script::SILENT;
    g_tx[(int)Transport::WIFI].script   = Script::ACK_OK;
    /* BLE is registered but the radio is down. */
    Protocol::instance().setTransportAvailable(Transport::BLE, false);

    TEST_ASSERT_EQUAL_INT(ESP_OK,
        Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::ON)));

    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::BLE].sends);
    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::WIFI].sends);
}

static void test_all_silent_reports_timeout(void) {
    for (auto& log : g_tx) {
        log.script = Script::SILENT;
    }
    TEST_ASSERT_EQUAL_INT(ESP_ERR_TIMEOUT,
        Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::ON)));

    /* Every transport tried exactly once, capped at PROTO_MAX_ATTEMPTS. */
    int total = 0;
    for (const auto& log : g_tx) {
        TEST_ASSERT_TRUE(log.sends <= 1);
        total += log.sends;
    }
    TEST_ASSERT_EQUAL_INT(PROTO_MAX_ATTEMPTS, total);
    TEST_ASSERT_EQUAL_UINT32(PROTO_MAX_ATTEMPTS, Protocol::instance().stats().ack_timeout);
}

static void test_rejection_stops_the_chain(void) {
    /* A peer that answers "BUSY" has a working radio. Walking on to four more
     * transports would collect four more BUSYs and waste 12 seconds. */
    g_route.default_transport = Transport::ESPNOW;
    g_tx[(int)Transport::ESPNOW].script = Script::ACK_FAIL;
    g_tx[(int)Transport::BLE].script    = Script::ACK_OK;

    AckStatus status = AckStatus::OK;
    TEST_ASSERT_EQUAL_INT(ESP_FAIL,
        Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::ON),
                                  nullptr, 0, &status));

    TEST_ASSERT_EQUAL_INT((int)AckStatus::BUSY, (int)status);
    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::ESPNOW].sends);
    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::BLE].sends);
}

static void test_tx_error_advances_the_chain(void) {
    /* A transport whose send() fails outright is as useless as a silent one,
     * and must not consume the whole retry budget by itself. */
    g_route.default_transport = Transport::ESPNOW;
    g_tx[(int)Transport::ESPNOW].script = Script::TX_ERROR;
    g_tx[(int)Transport::BLE].script    = Script::ACK_OK;

    TEST_ASSERT_EQUAL_INT(ESP_OK,
        Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::ON)));
    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::BLE].sends);
}

static void test_unknown_peer_is_not_found(void) {
    g_route_known = false;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND,
        Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::ON)));
    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::ESPNOW].sends);
}

static void test_send_rejects_broadcast_uid(void) {
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG,
        Protocol::instance().send(UID_BROADCAST, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::ON)));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG,
        Protocol::instance().send(UID_NONE, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::ON)));
}

static void test_unicast_preferred_when_link_addr_known(void) {
    const uint8_t mac[6] = {0x02, 0, 0, 0, 0, 0xBB};
    std::memcpy(g_route.link_addr, mac, 6);
    g_route.link_addr_valid = true;
    g_tx[(int)Transport::ESPNOW].script = Script::ACK_OK;

    Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                              static_cast<uint8_t>(FnLight::ON));
    TEST_ASSERT_TRUE(g_tx[(int)Transport::ESPNOW].last_was_unicast);
}

/* ─── Broadcast ──────────────────────────────────────────────────────────── */

static void test_broadcast_hits_every_ready_transport(void) {
    Protocol::instance().setTransportAvailable(Transport::ZIGBEE, false);
    TEST_ASSERT_EQUAL_INT(ESP_OK,
        Protocol::instance().broadcast(DeviceType::MAIN_CONTROLLER,
                                       static_cast<uint8_t>(FnCommon::WAKE_POLL)));

    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::ESPNOW].sends);
    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::BLE].sends);
    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::WIFI].sends);
    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::LORA].sends);
    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::ZIGBEE].sends);
    TEST_ASSERT_FALSE(g_tx[(int)Transport::ESPNOW].last_was_unicast);
}

/* ─── Receive ────────────────────────────────────────────────────────────── */

static void test_command_dispatched_and_auto_acked(void) {
    MessagePacket in;
    const uint8_t pct = 40;
    protoBuildMessage(in, PEER_UID, SELF_UID, DeviceType::MAIN_CONTROLLER,
                      static_cast<uint8_t>(FnCommon::PING), 9, &pct, 1);

    TEST_ASSERT_EQUAL_INT(ESP_OK,
        Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&in),
                                    sizeof(in), Transport::ESPNOW, nullptr));

    TEST_ASSERT_EQUAL_INT(1, g_cmd_calls);
    TEST_ASSERT_EQUAL_UINT16(PEER_UID, g_cmd_src);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnCommon::PING), g_cmd_fn);
    TEST_ASSERT_EQUAL_UINT8(1, g_cmd_len);
    TEST_ASSERT_EQUAL_UINT8(40, g_cmd_params[0]);

    /* An ACK must have gone back out on the transport it arrived on. */
    TEST_ASSERT_EQUAL_INT(1, g_tx[(int)Transport::ESPNOW].sends);
    AckPacket ack;
    std::memcpy(&ack, g_tx[(int)Transport::ESPNOW].last_frame, sizeof(ack));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(PacketType::ACK), ack.packet_type);
    TEST_ASSERT_EQUAL_UINT8(9, ack.seq_id);
    TEST_ASSERT_EQUAL_UINT16(PEER_UID, ack.dst_uid);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AckStatus::OK), ack.status);
}

static void test_handler_status_travels_in_the_ack(void) {
    g_cmd_result = AckStatus::BAD_PARAMS;
    MessagePacket in;
    protoBuildMessage(in, PEER_UID, SELF_UID, DeviceType::MAIN_CONTROLLER,
                      static_cast<uint8_t>(FnCommon::PING), 11, nullptr, 0);
    Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&in),
                                sizeof(in), Transport::ESPNOW, nullptr);

    AckPacket ack;
    std::memcpy(&ack, g_tx[(int)Transport::ESPNOW].last_frame, sizeof(ack));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AckStatus::BAD_PARAMS), ack.status);
}

static void test_broadcast_command_is_dispatched_but_never_acked(void) {
    /* Twenty devices ACKing one WAKE_POLL simultaneously is a broadcast storm.
     * The command still has to run, though. */
    MessagePacket in;
    protoBuildMessage(in, PEER_UID, UID_BROADCAST, DeviceType::MAIN_CONTROLLER,
                      static_cast<uint8_t>(FnCommon::WAKE_POLL), 12, nullptr, 0);
    Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&in),
                                sizeof(in), Transport::ESPNOW, nullptr);

    TEST_ASSERT_EQUAL_INT(1, g_cmd_calls);
    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::ESPNOW].sends);
}

static void test_state_report_bypasses_ack(void) {
    uint8_t p[8];
    protoPutF32(p + 0, 21.75f);
    protoPutF32(p + 4, 48.5f);

    MessagePacket in;
    protoBuildMessage(in, PEER_UID, SELF_UID, DeviceType::SENSOR,
                      static_cast<uint8_t>(FnSensor::REPORT_CLIMATE), 13, p, 8);
    Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&in),
                                sizeof(in), Transport::ESPNOW, nullptr);

    TEST_ASSERT_EQUAL_INT(1, g_state_calls);
    TEST_ASSERT_EQUAL_INT(0, g_cmd_calls);
    TEST_ASSERT_EQUAL_FLOAT(21.75f, g_state_temp);
    TEST_ASSERT_EQUAL_FLOAT(48.5f,  g_state_hum);
    TEST_ASSERT_EQUAL_INT(0, g_tx[(int)Transport::ESPNOW].sends);
}

static void test_state_response_routed_to_state_handler(void) {
    MessagePacket in;
    const uint8_t st[6] = {1, 80, 255, 128, 0, 50};
    protoBuildMessage(in, PEER_UID, SELF_UID, DeviceType::LIGHT,
                      static_cast<uint8_t>(FnCommon::STATE_RESPONSE), 14, st, 6);
    Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&in),
                                sizeof(in), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_INT(1, g_state_calls);
    TEST_ASSERT_EQUAL_INT(0, g_cmd_calls);
}

static void test_foreign_message_offered_then_dropped(void) {
    MessagePacket in;
    protoBuildMessage(in, 0x0001, 0x0999, DeviceType::LIGHT,
                      static_cast<uint8_t>(FnLight::ON), 15, nullptr, 0);

    g_foreign_claims = false;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND,
        Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&in),
                                    sizeof(in), Transport::ESPNOW, nullptr));
    TEST_ASSERT_EQUAL_INT(1, g_foreign_calls);
    TEST_ASSERT_EQUAL_INT(0, g_cmd_calls);

    /* A room controller that forwards it claims the frame. */
    g_foreign_claims = true;
    TEST_ASSERT_EQUAL_INT(ESP_OK,
        Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&in),
                                    sizeof(in), Transport::ESPNOW, nullptr));
    TEST_ASSERT_EQUAL_INT(2, g_foreign_calls);
}

static void test_announcement_dispatched(void) {
    AnnouncementPacket a;
    protoBuildAnnouncement(a, UID_BROADCAST, DeviceType::LIGHT,
                           TRANSPORT_MASK_ESPNOW, 0x0102, 1, STATE_PAIRING, 0,
                           UID_NONE);
    Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&a),
                                sizeof(a), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_INT(1, g_announce_calls);
    TEST_ASSERT_EQUAL_UINT16(UID_BROADCAST, g_announce_uid);
    TEST_ASSERT_EQUAL_UINT8(PROTO_PARAM_MAX, a.max_param_len);
}

static void test_peer_seen_reports_arrival_transport(void) {
    MessagePacket in;
    protoBuildMessage(in, PEER_UID, SELF_UID, DeviceType::MAIN_CONTROLLER,
                      static_cast<uint8_t>(FnCommon::PING), 16, nullptr, 0);
    Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&in),
                                sizeof(in), Transport::LORA, nullptr);
    TEST_ASSERT_EQUAL_INT(1, g_peer_seen_calls);
    TEST_ASSERT_EQUAL_INT((int)Transport::LORA, (int)g_peer_seen_via);
}

static void test_malformed_frame_counted_and_dropped(void) {
    uint8_t junk[22] = {0};
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_CRC,
        Protocol::instance().ingest(junk, sizeof(junk), Transport::ESPNOW, nullptr));
    TEST_ASSERT_EQUAL_UINT32(1, Protocol::instance().stats().rx_dropped);
    TEST_ASSERT_EQUAL_INT(0, g_cmd_calls);
}

static void test_stale_ack_does_not_leak_into_next_send(void) {
    /*
     * Regression guard. An ACK that arrives after its attempt timed out must
     * not leave a token behind, or the *next* send() returns instantly with
     * whatever status the stale ACK carried.
     */
    AckPacket stale;
    protoBuildAck(stale, PEER_UID, SELF_UID, 200, AckStatus::OK);
    Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&stale),
                                sizeof(stale), Transport::ESPNOW, nullptr);

    for (auto& log : g_tx) {
        log.script = Script::SILENT;
    }
    TEST_ASSERT_EQUAL_INT(ESP_ERR_TIMEOUT,
        Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                                  static_cast<uint8_t>(FnLight::ON)));
}

/* ─── Encryption ─────────────────────────────────────────────────────────── */

static void test_frames_are_sealed_when_key_present(void) {
    test_secure_set_enabled(true);
    g_tx[(int)Transport::ESPNOW].script = Script::SILENT;

    Protocol::instance().send(PEER_UID, DeviceType::LIGHT,
                              static_cast<uint8_t>(FnLight::ON));

    /* What went out must not be a readable v2 frame. */
    const TransportLog& log = g_tx[(int)Transport::ESPNOW];
    TEST_ASSERT_TRUE(log.sends >= 1);
    TEST_ASSERT_TRUE(log.last_len > sizeof(MessagePacket));
    PacketType type;
    TEST_ASSERT_NOT_EQUAL((int)ProtoParse::OK,
                          (int)protoInspect(log.last_frame, log.last_len, &type));

    test_secure_set_enabled(false);
}

static void test_plaintext_command_rejected_when_key_present(void) {
    /* Fail-secure: an attacker who cannot forge the GCM tag cannot inject a
     * command just by omitting encryption entirely. */
    test_secure_set_enabled(true);

    MessagePacket in;
    protoBuildMessage(in, PEER_UID, SELF_UID, DeviceType::MAIN_CONTROLLER,
                      static_cast<uint8_t>(FnCommon::FACTORY_RESET), 21, nullptr, 0);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_MAC,
        Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&in),
                                    sizeof(in), Transport::ESPNOW, nullptr));
    TEST_ASSERT_EQUAL_INT(0, g_cmd_calls);

    test_secure_set_enabled(false);
}

static void test_plaintext_announcement_still_accepted(void) {
    /* The pairing bootstrap. A factory-fresh device has no key yet; if its
     * announcement were dropped it could never join an encrypted network. */
    test_secure_set_enabled(true);

    AnnouncementPacket a;
    protoBuildAnnouncement(a, UID_BROADCAST, DeviceType::LIGHT,
                           TRANSPORT_MASK_ESPNOW, 0x0102, 1, STATE_PAIRING, 0,
                           UID_NONE);
    TEST_ASSERT_EQUAL_INT(ESP_OK,
        Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&a),
                                    sizeof(a), Transport::ESPNOW, nullptr));
    TEST_ASSERT_EQUAL_INT(1, g_announce_calls);

    test_secure_set_enabled(false);
}

static void test_sealed_frame_round_trips(void) {
    test_secure_set_enabled(true);
    g_tx[(int)Transport::ESPNOW].script = Script::SILENT;

    /* Capture a sealed frame, then feed it back in: it must decrypt, parse
     * and dispatch exactly as the plaintext path does. */
    MessagePacket out;
    protoBuildMessage(out, PEER_UID, SELF_UID, DeviceType::MAIN_CONTROLLER,
                      static_cast<uint8_t>(FnCommon::PING), 22, nullptr, 0);
    uint8_t sealed[SecureChannel::MAX_FRAME];
    size_t sealed_len = 0;
    TEST_ASSERT_EQUAL_INT(ESP_OK,
        SecureChannel::instance().encrypt(reinterpret_cast<const uint8_t*>(&out),
                                          sizeof(out), sealed, &sealed_len));

    TEST_ASSERT_EQUAL_INT(ESP_OK,
        Protocol::instance().ingest(sealed, sealed_len, Transport::ESPNOW, nullptr));
    TEST_ASSERT_EQUAL_INT(1, g_cmd_calls);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnCommon::PING), g_cmd_fn);

    test_secure_set_enabled(false);
}

/* ─── Naming ─────────────────────────────────────────────────────────────── */

static void test_names_never_null_and_are_type_scoped(void) {
    TEST_ASSERT_EQUAL_STRING("LIGHT", deviceTypeName(DeviceType::LIGHT));
    TEST_ASSERT_EQUAL_STRING("INVALID", deviceTypeName(static_cast<DeviceType>(0x77)));

    /* Same code, different meaning depending on device type. */
    TEST_ASSERT_EQUAL_STRING("SET_BRIGHTNESS",
        functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS)));
    TEST_ASSERT_EQUAL_STRING("READ_MOTION",
        functionName(DeviceType::SENSOR, static_cast<uint8_t>(FnSensor::READ_MOTION)));

    /* Universal codes outrank the per-type tables. */
    TEST_ASSERT_EQUAL_STRING("PAIR_DEVICE",
        functionName(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::PAIR_DEVICE)));
    TEST_ASSERT_EQUAL_STRING("FN_?", functionName(DeviceType::LIGHT, 0x7E));

    TEST_ASSERT_EQUAL_STRING("BUSY", ackStatusName(AckStatus::BUSY));
    TEST_ASSERT_EQUAL_STRING("LoRa", transportName(Transport::LORA));
    TEST_ASSERT_EQUAL_STRING("BAD_MAGIC", protoParseName(ProtoParse::BAD_MAGIC));
}

static void test_state_report_classification(void) {
    TEST_ASSERT_TRUE(fnIsStateReport(DeviceType::LIGHT,
                     static_cast<uint8_t>(FnCommon::STATE_RESPONSE)));
    TEST_ASSERT_TRUE(fnIsStateReport(DeviceType::SENSOR,
                     static_cast<uint8_t>(FnSensor::REPORT_CLIMATE)));
    /* Same numeric code on a light is a command (FnLight::FADE_TO), not a
     * report — the classification has to be type-aware. */
    TEST_ASSERT_FALSE(fnIsStateReport(DeviceType::LIGHT,
                      static_cast<uint8_t>(FnSensor::REPORT_CLIMATE)));
    TEST_ASSERT_FALSE(fnIsStateReport(DeviceType::LIGHT,
                      static_cast<uint8_t>(FnLight::ON)));
}

/* ─── Runner ─────────────────────────────────────────────────────────────── */

int main(void) {
    bootOnce();
    UNITY_BEGIN();

    RUN_TEST(test_packet_sizes_are_pinned);
    RUN_TEST(test_message_wire_layout);
    RUN_TEST(test_float32_sensor_round_trip);
    RUN_TEST(test_inspect_rejects_bad_frames);
    RUN_TEST(test_oversized_params_rejected);
    RUN_TEST(test_device_list_variable_length);

    RUN_TEST(test_identity_uid_rules);
    RUN_TEST(test_uid_helpers);

    RUN_TEST(test_default_transport_used_first_and_alone);
    RUN_TEST(test_falls_back_when_default_is_silent);
    RUN_TEST(test_default_transport_not_retried_in_the_walk);
    RUN_TEST(test_unsupported_transports_are_skipped);
    RUN_TEST(test_downed_transports_are_skipped);
    RUN_TEST(test_all_silent_reports_timeout);
    RUN_TEST(test_rejection_stops_the_chain);
    RUN_TEST(test_tx_error_advances_the_chain);
    RUN_TEST(test_unknown_peer_is_not_found);
    RUN_TEST(test_send_rejects_broadcast_uid);
    RUN_TEST(test_unicast_preferred_when_link_addr_known);
    RUN_TEST(test_broadcast_hits_every_ready_transport);

    RUN_TEST(test_command_dispatched_and_auto_acked);
    RUN_TEST(test_handler_status_travels_in_the_ack);
    RUN_TEST(test_broadcast_command_is_dispatched_but_never_acked);
    RUN_TEST(test_state_report_bypasses_ack);
    RUN_TEST(test_state_response_routed_to_state_handler);
    RUN_TEST(test_foreign_message_offered_then_dropped);
    RUN_TEST(test_announcement_dispatched);
    RUN_TEST(test_peer_seen_reports_arrival_transport);
    RUN_TEST(test_malformed_frame_counted_and_dropped);
    RUN_TEST(test_stale_ack_does_not_leak_into_next_send);

    RUN_TEST(test_frames_are_sealed_when_key_present);
    RUN_TEST(test_plaintext_command_rejected_when_key_present);
    RUN_TEST(test_plaintext_announcement_still_accepted);
    RUN_TEST(test_sealed_frame_round_trips);

    RUN_TEST(test_names_never_null_and_are_type_scoped);
    RUN_TEST(test_state_report_classification);

    return UNITY_END();
}
