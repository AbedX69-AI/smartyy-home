/**
 * Host-side Unity tests for MessageProtocol (32-byte MAC-addressed packets).
 *
 * A capture transport replaces ESP-NOW: everything the protocol "sends" is
 * recorded so tests can assert on the exact wire bytes.
 */
#include <cstring>
#include <vector>
#include "unity.h"
#include "message_protocol.h"
#include "device_registry.h"   /* TRANSPORT_* bits */
#include "esp_timer.h"

/* Self MAC injected by the esp_read_mac stub. */
static const uint8_t SELF[6]   = {0x02, 0x00, 0x00, 0x00, 0x00, 0xAA};
static const uint8_t PEER[6]   = {0x02, 0x00, 0x00, 0x00, 0x00, 0xBB};
static const uint8_t BCAST[6]  = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

/* ── Capture transport ───────────────────────────────────────────────── */
struct Sent { bool unicast; uint8_t dst[6]; MessagePacket pkt; };
static std::vector<Sent> g_sent;

static void install_capture_transport(MessageProtocol& mp) {
    /* MessageProtocol is a singleton and registerTransport() appends —
     * register the capture transport exactly once across all tests. */
    static bool installed = false;
    if (installed) return;
    installed = true;
    mp.registerTransport(TRANSPORT_ESPNOW,
        /* broadcast */
        [](const uint8_t* data, uint8_t len) -> esp_err_t {
            Sent s{}; s.unicast = false;
            memcpy(&s.pkt, data, len < sizeof(MessagePacket) ? len : sizeof(MessagePacket));
            g_sent.push_back(s);
            return ESP_OK;
        },
        /* unicast */
        [](const uint8_t dst[6], const uint8_t* data, uint8_t len) -> esp_err_t {
            Sent s{}; s.unicast = true; memcpy(s.dst, dst, 6);
            memcpy(&s.pkt, data, len < sizeof(MessagePacket) ? len : sizeof(MessagePacket));
            g_sent.push_back(s);
            return ESP_OK;
        });
}

/* ── Handler capture ─────────────────────────────────────────────────── */
static int   g_cmd_calls;
static CmdId g_last_cmd;
static uint8_t g_last_payload[MSG_PAYLOAD_MAX];
static uint8_t g_last_len;
static AckStatus g_ack_to_return;

static int g_state_calls;
static CmdId g_last_state_id;

/* Build an inbound packet as a peer device would. */
static MessagePacket make_pkt(MsgType type, CmdId cmd, const uint8_t dst[6],
                              const uint8_t* payload = nullptr, uint8_t len = 0,
                              uint16_t seq = 7) {
    MessagePacket p{};
    p.magic = 0x534D4D53;           /* MSG_MAGIC "SMMS" */
    p.msg_type = (uint8_t)type;
    p.cmd_id = (uint8_t)cmd;
    p.seq = seq;
    memcpy(p.src_mac, PEER, 6);
    memcpy(p.dst_mac, dst, 6);
    p.payload_len = len;
    if (payload && len) memcpy(p.payload, payload, len > MSG_PAYLOAD_MAX ? MSG_PAYLOAD_MAX : len);
    return p;
}

void setUp(void) {
    g_sent.clear();
    g_cmd_calls = 0; g_state_calls = 0; g_last_len = 0;
    g_ack_to_return = AckStatus::OK;

    MessageProtocol& mp = MessageProtocol::instance();
    mp.begin();
    install_capture_transport(mp);
    mp.setCommandHandler([](CmdId cmd, const uint8_t* pl, uint8_t len, const uint8_t*) {
        g_cmd_calls++; g_last_cmd = cmd; g_last_len = len;
        if (pl && len) memcpy(g_last_payload, pl, len);
        return g_ack_to_return;
    });
    mp.setStateHandler([](CmdId id, const uint8_t*, uint8_t, const uint8_t*) {
        g_state_calls++; g_last_state_id = id;
    });
}

void tearDown(void) {}

/* ── Packet size / layout ────────────────────────────────────────────── */

static void test_packet_is_32_bytes(void) {
    TEST_ASSERT_EQUAL_UINT(32, sizeof(MessagePacket));
}

/* ── Send paths ──────────────────────────────────────────────────────── */

static void test_send_command_unicast_wire_format(void) {
    uint8_t level = 128;
    MessageProtocol::instance().sendCommand(PEER, CmdId::SET_LEVEL, &level, 1);

    TEST_ASSERT_EQUAL_INT(1, (int)g_sent.size());
    const Sent& s = g_sent[0];
    TEST_ASSERT_TRUE(s.unicast);
    TEST_ASSERT_EQUAL_MEMORY(PEER, s.dst, 6);
    TEST_ASSERT_EQUAL_HEX32(0x534D4D53, s.pkt.magic);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)MsgType::COMMAND, s.pkt.msg_type);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)CmdId::SET_LEVEL, s.pkt.cmd_id);
    TEST_ASSERT_EQUAL_MEMORY(SELF, s.pkt.src_mac, 6);
    TEST_ASSERT_EQUAL_MEMORY(PEER, s.pkt.dst_mac, 6);
    TEST_ASSERT_EQUAL_UINT8(1, s.pkt.payload_len);
    TEST_ASSERT_EQUAL_UINT8(128, s.pkt.payload[0]);
}

static void test_broadcast_command_goes_out_broadcast(void) {
    MessageProtocol::instance().broadcastCommand(CmdId::OFF);
    TEST_ASSERT_EQUAL_INT(1, (int)g_sent.size());
    TEST_ASSERT_FALSE(g_sent[0].unicast);
    TEST_ASSERT_EQUAL_MEMORY(BCAST, g_sent[0].pkt.dst_mac, 6);
}

static void test_seq_increments_per_send(void) {
    MessageProtocol& mp = MessageProtocol::instance();
    mp.broadcastCommand(CmdId::PING);
    mp.broadcastCommand(CmdId::PING);
    TEST_ASSERT_EQUAL_INT(2, (int)g_sent.size());
    TEST_ASSERT_EQUAL_UINT16(g_sent[0].pkt.seq + 1, g_sent[1].pkt.seq);
}

static void test_broadcast_state_alias(void) {
    uint8_t st[2] = {1, 200};
    MessageProtocol::instance().broadcastState(CmdId::REPORT_LIGHT_STATE, st, 2);
    TEST_ASSERT_EQUAL_INT(1, (int)g_sent.size());
    TEST_ASSERT_EQUAL_UINT8((uint8_t)MsgType::STATE, g_sent[0].pkt.msg_type);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)CmdId::REPORT_LIGHT_STATE, g_sent[0].pkt.cmd_id);
    TEST_ASSERT_EQUAL_UINT8(200, g_sent[0].pkt.payload[1]);
}

/* ── Receive paths ───────────────────────────────────────────────────── */

static void test_command_dispatch_and_auto_ack(void) {
    uint8_t lvl = 42;
    MessagePacket in = make_pkt(MsgType::COMMAND, CmdId::SET_LEVEL, SELF, &lvl, 1, 99);
    esp_err_t err = MessageProtocol::instance().processMessage((uint8_t*)&in, sizeof(in));

    TEST_ASSERT_EQUAL_INT(ESP_OK, err);
    TEST_ASSERT_EQUAL_INT(1, g_cmd_calls);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)CmdId::SET_LEVEL, (uint8_t)g_last_cmd);
    TEST_ASSERT_EQUAL_UINT8(42, g_last_payload[0]);

    /* auto-ACK went back to the sender echoing seq */
    TEST_ASSERT_EQUAL_INT(1, (int)g_sent.size());
    TEST_ASSERT_TRUE(g_sent[0].unicast);
    TEST_ASSERT_EQUAL_MEMORY(PEER, g_sent[0].dst, 6);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)MsgType::ACK, g_sent[0].pkt.msg_type);
    TEST_ASSERT_EQUAL_UINT16(99, g_sent[0].pkt.seq);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)AckStatus::OK, g_sent[0].pkt.status);
}

static void test_ack_reports_handler_status(void) {
    g_ack_to_return = AckStatus::FAIL;
    MessagePacket in = make_pkt(MsgType::COMMAND, CmdId::ON, SELF);
    MessageProtocol::instance().processMessage((uint8_t*)&in, sizeof(in));
    TEST_ASSERT_EQUAL_UINT8((uint8_t)AckStatus::FAIL, g_sent[0].pkt.status);
}

static void test_broadcast_command_also_dispatched(void) {
    MessagePacket in = make_pkt(MsgType::COMMAND, CmdId::TOGGLE, BCAST);
    MessageProtocol::instance().processMessage((uint8_t*)&in, sizeof(in));
    TEST_ASSERT_EQUAL_INT(1, g_cmd_calls);
}

static void test_message_for_other_device_ignored(void) {
    const uint8_t OTHER[6] = {0x02, 0, 0, 0, 0, 0xCC};
    MessagePacket in = make_pkt(MsgType::COMMAND, CmdId::ON, OTHER);
    esp_err_t err = MessageProtocol::instance().processMessage((uint8_t*)&in, sizeof(in));
    TEST_ASSERT_EQUAL_INT(ESP_OK, err);
    TEST_ASSERT_EQUAL_INT(0, g_cmd_calls);
    TEST_ASSERT_EQUAL_INT(0, (int)g_sent.size());
}

static void test_own_message_ignored(void) {
    MessagePacket in = make_pkt(MsgType::COMMAND, CmdId::ON, SELF);
    memcpy(in.src_mac, SELF, 6);   /* pretend we sent it */
    MessageProtocol::instance().processMessage((uint8_t*)&in, sizeof(in));
    TEST_ASSERT_EQUAL_INT(0, g_cmd_calls);
}

static void test_bad_magic_rejected(void) {
    MessagePacket in = make_pkt(MsgType::COMMAND, CmdId::ON, SELF);
    in.magic = 0xDEADBEEF;
    esp_err_t err = MessageProtocol::instance().processMessage((uint8_t*)&in, sizeof(in));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, err);
    TEST_ASSERT_EQUAL_INT(0, g_cmd_calls);
}

static void test_short_packet_rejected(void) {
    uint8_t junk[10] = {};
    esp_err_t err = MessageProtocol::instance().processMessage(junk, sizeof(junk));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_SIZE, err);
}

static void test_oversized_payload_len_clamped(void) {
    /* malicious packet: payload_len=255 must be clamped to MSG_PAYLOAD_MAX */
    MessagePacket in = make_pkt(MsgType::COMMAND, CmdId::ON, SELF);
    in.payload_len = 255;
    MessageProtocol::instance().processMessage((uint8_t*)&in, sizeof(in));
    TEST_ASSERT_EQUAL_INT(1, g_cmd_calls);
    TEST_ASSERT_TRUE(g_last_len <= MSG_PAYLOAD_MAX);
}

static void test_state_report_dispatched(void) {
    uint8_t st[2] = {1, 77};
    MessagePacket in = make_pkt(MsgType::STATE, CmdId::REPORT_LIGHT_STATE, BCAST, st, 2);
    MessageProtocol::instance().processMessage((uint8_t*)&in, sizeof(in));
    TEST_ASSERT_EQUAL_INT(1, g_state_calls);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)CmdId::REPORT_LIGHT_STATE, (uint8_t)g_last_state_id);
    TEST_ASSERT_EQUAL_INT(0, (int)g_sent.size());   /* states aren't ACKed */
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_packet_is_32_bytes);
    RUN_TEST(test_send_command_unicast_wire_format);
    RUN_TEST(test_broadcast_command_goes_out_broadcast);
    RUN_TEST(test_seq_increments_per_send);
    RUN_TEST(test_broadcast_state_alias);
    RUN_TEST(test_command_dispatch_and_auto_ack);
    RUN_TEST(test_ack_reports_handler_status);
    RUN_TEST(test_broadcast_command_also_dispatched);
    RUN_TEST(test_message_for_other_device_ignored);
    RUN_TEST(test_own_message_ignored);
    RUN_TEST(test_bad_magic_rejected);
    RUN_TEST(test_short_packet_rejected);
    RUN_TEST(test_oversized_payload_len_clamped);
    RUN_TEST(test_state_report_dispatched);
    return UNITY_END();
}
