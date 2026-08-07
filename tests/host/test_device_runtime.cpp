/**
 * Host-side Unity tests for the shared device runtime.
 *
 * This is the code every device firmware now depends on, so a bug here is a
 * bug in all six at once. The behaviour worth pinning:
 *
 *   - universal codes are handled by the runtime, never by the device
 *   - a device is guarded against being addressed as the wrong type
 *   - REBOOT does not reset inside the receive path, or the ACK never ships
 *   - QUERY_STATE replies from the same status provider the heartbeat uses,
 *     so a controller parses one layout
 */
#include <cstdio>
#include <cstring>

#include "unity.h"

#include "config_store.h"
#include "device_runtime.h"
#include "secure_channel.h"
#include "esp_timer.h"
#include "protocol.h"

extern "C" void test_time_set_us(int64_t us);
extern "C" void test_time_advance_us(int64_t us);

static DeviceRuntime& rt() {
    return DeviceRuntime::instance();
}

static constexpr uint16_t SELF_UID = 0x0240;
static constexpr uint16_t CTRL_UID = 0x0001;

/* ─── Capture transport ──────────────────────────────────────────────────── */

struct Frame {
    uint8_t data[PROTO_FRAME_MAX];
    size_t len;
};
static Frame g_sent[16];
static int g_sent_count;

static void resetSent() {
    g_sent_count = 0;
    std::memset(g_sent, 0, sizeof(g_sent));
}

static esp_err_t capture(const uint8_t* d, size_t l) {
    if (g_sent_count < 16) {
        Frame& f = g_sent[g_sent_count++];
        f.len    = (l < PROTO_FRAME_MAX) ? l : PROTO_FRAME_MAX;
        std::memcpy(f.data, d, f.len);
    }
    return ESP_OK;
}

static bool lastOf(PacketType want, void* out, size_t size) {
    for (int i = g_sent_count - 1; i >= 0; i--) {
        PacketType t;
        if (protoInspect(g_sent[i].data, g_sent[i].len, &t) == ProtoParse::OK && t == want) {
            std::memcpy(out, g_sent[i].data, size);
            return true;
        }
    }
    return false;
}

/* ─── Fake device ────────────────────────────────────────────────────────── */

static int g_device_calls;
static uint8_t g_device_fn;
static AckStatus g_device_result;
static int g_identify_calls;
static int g_shutdown_calls;

static bool g_is_on    = false;
static uint8_t g_level = 40;

static AckStatus fakeCommand(uint16_t, uint8_t fn, const uint8_t* params, uint8_t len) {
    g_device_calls++;
    g_device_fn = fn;
    if (fn == static_cast<uint8_t>(FnLight::SET_BRIGHTNESS) && len >= 1) {
        g_level = params[0];
        g_is_on = params[0] > 0;
    }
    return g_device_result;
}

static uint8_t fakeStatus(uint8_t* out, uint8_t max) {
    if (max < 6)
        return 0;
    out[0] = g_is_on ? 1 : 0;
    out[1] = g_level;
    out[2] = 255;
    out[3] = 255;
    out[4] = 255;
    out[5] = 50;
    return 6;
}

/** Deliver a command to the runtime as if it arrived over the air. */
static void deliver(DeviceType as_type, uint8_t fn, const uint8_t* params = nullptr,
                    uint8_t len = 0, uint16_t dst = SELF_UID, uint8_t seq = 1) {
    MessagePacket m;
    protoBuildMessage(m, CTRL_UID, dst, as_type, fn, seq, params, len);
    rt().ingest(reinterpret_cast<const uint8_t*>(&m), sizeof(m), Transport::ESPNOW, nullptr);
}

/** @return The AckStatus of the last ACK transmitted. */
static AckStatus lastAckStatus() {
    AckPacket a;
    if (!lastOf(PacketType::ACK, &a, sizeof(a))) {
        return AckStatus::FAIL;
    }
    return static_cast<AckStatus>(a.status);
}

static void bootOnce() {
    static bool booted = false;
    if (booted)
        return;
    booted = true;

    ConfigStore::instance().begin();
    Protocol::instance().begin();
    Protocol::instance().registerTransport(
            Transport::ESPNOW, capture,
            [](const uint8_t*, const uint8_t* d, size_t l) { return capture(d, l); });
    Protocol::instance().setPeerLookup([](uint16_t, PeerRoute& out) {
        out.supported_transports = TRANSPORT_MASK_ESPNOW;
        return true;
    });
}

void setUp(void) {
    test_time_set_us(1000000);
    bootOnce();
    test_config_reset();
    ConfigStore::instance().begin();

    g_device_calls   = 0;
    g_device_fn      = 0;
    g_device_result  = AckStatus::OK;
    g_identify_calls = 0;
    g_shutdown_calls = 0;
    g_is_on          = false;
    g_level          = 40;

    DeviceRuntimeConfig cfg;
    cfg.type         = DeviceType::LIGHT;
    cfg.fw_version   = 0x0200;
    cfg.on_command   = fakeCommand;
    cfg.status       = fakeStatus;
    cfg.on_identify  = []() { g_identify_calls++; };
    cfg.on_shutdown  = []() { g_shutdown_calls++; };
    cfg.start_espnow = false; /* the capture transport is already registered */
    rt().begin(cfg);

    DeviceIdentity::instance().setUid(SELF_UID);
    resetSent();
}

void tearDown(void) {}

/* ─── Configuration ──────────────────────────────────────────────────────── */

static void test_begin_requires_the_essentials(void) {
    DeviceRuntimeConfig bad;
    bad.start_espnow = false;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, rt().begin(bad));

    bad.type = DeviceType::LIGHT;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, rt().begin(bad));

    bad.on_command = fakeCommand;
    /* Still no status provider: heartbeats and QUERY_STATE would both be
     * silently empty, which is worse than refusing to start. */
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, rt().begin(bad));
}

/* ─── Universal codes ────────────────────────────────────────────────────── */

static void test_ping_is_handled_without_the_device(void) {
    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::PING));
    TEST_ASSERT_EQUAL_INT((int)AckStatus::OK, (int)lastAckStatus());
    /* The whole point: a device firmware never implements PING. */
    TEST_ASSERT_EQUAL_INT(0, g_device_calls);
}

static void test_identify_calls_the_device_hook(void) {
    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::IDENTIFY));
    TEST_ASSERT_EQUAL_INT(1, g_identify_calls);
    TEST_ASSERT_EQUAL_INT((int)AckStatus::OK, (int)lastAckStatus());
    TEST_ASSERT_EQUAL_INT(0, g_device_calls);
}

static void test_query_state_replies_from_the_status_provider(void) {
    g_is_on = true;
    g_level = 77;
    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::QUERY_STATE));

    /* Same payload the heartbeat sends, so a controller parses one layout. */
    MessagePacket reply;
    TEST_ASSERT_TRUE(lastOf(PacketType::MESSAGE, &reply, sizeof(reply)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnCommon::STATE_RESPONSE), reply.function_code);
    TEST_ASSERT_EQUAL_UINT8(6, reply.param_len);
    TEST_ASSERT_EQUAL_UINT8(1, reply.params[0]);
    TEST_ASSERT_EQUAL_UINT8(77, reply.params[1]);
}

static void test_wake_poll_and_suppression_reach_the_heartbeat(void) {
    HeartbeatSender& hb = HeartbeatSender::instance();

    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::SUPPRESS_BEAT));
    TEST_ASSERT_TRUE(hb.isSuppressed());

    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::RESUME_BEAT));
    TEST_ASSERT_FALSE(hb.isSuppressed());

    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::SUPPRESS_BEAT));
    TEST_ASSERT_TRUE(hb.isSuppressed());
    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::WAKE_POLL), nullptr, 0,
            UID_BROADCAST);
    TEST_ASSERT_FALSE(hb.isSuppressed());
}

static void test_reboot_defers_rather_than_resetting_in_the_receive_path(void) {
    /*
     * The runtime must not reset while handling the frame: the ACK has not
     * been transmitted yet, and the sender would wait out its entire fallback
     * chain for a reply that was never sent.
     */
    TEST_ASSERT_FALSE(rt().rebootPending());
    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::REBOOT));

    TEST_ASSERT_EQUAL_INT((int)AckStatus::OK, (int)lastAckStatus());
    TEST_ASSERT_EQUAL_INT(1, g_shutdown_calls);
    TEST_ASSERT_TRUE(rt().rebootPending());
}

static void test_a_reboot_writes_the_replay_marks_first(void) {
    /*
     * The marks are otherwise written every few minutes to spare the flash,
     * which leaves everything since the last write replayable across a power
     * loss. A reboot the device was *asked* for is the case where that is
     * avoidable, so it flushes on the way down.
     */
    SecureChannel::instance().resetFlushes();
    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::REBOOT));
    TEST_ASSERT_EQUAL_INT(1, SecureChannel::instance().flushes());
}

static void test_a_factory_reset_writes_the_replay_marks_first(void) {
    SecureChannel::instance().resetFlushes();
    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::FACTORY_RESET));
    TEST_ASSERT_EQUAL_INT(1, SecureChannel::instance().flushes());
}

static void test_factory_reset_unpairs_and_defers(void) {
    TEST_ASSERT_TRUE(DeviceIdentity::instance().isPaired());
    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::FACTORY_RESET));

    TEST_ASSERT_EQUAL_INT((int)AckStatus::OK, (int)lastAckStatus());
    TEST_ASSERT_FALSE(DeviceIdentity::instance().isPaired());
    TEST_ASSERT_TRUE(rt().rebootPending());
    TEST_ASSERT_TRUE(rt().isSeekingPairing());
}

/* ─── Type guard ─────────────────────────────────────────────────────────── */

static void test_device_codes_reach_the_device(void) {
    const uint8_t pct = 65;
    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), &pct, 1);
    TEST_ASSERT_EQUAL_INT(1, g_device_calls);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), g_device_fn);
    TEST_ASSERT_EQUAL_UINT8(65, g_level);
}

static void test_wrong_device_type_is_refused(void) {
    /*
     * Function codes are only unique within a device type. A controller with a
     * stale registry addressing this light as a garage door would otherwise
     * apply OPEN (0x01) as ON (0x01) — a real fault, not a theoretical one.
     */
    deliver(DeviceType::GARAGE_DOOR, static_cast<uint8_t>(FnGarage::OPEN));
    TEST_ASSERT_EQUAL_INT((int)AckStatus::WRONG_TYPE, (int)lastAckStatus());
    TEST_ASSERT_EQUAL_INT(0, g_device_calls);
}

static void test_universal_codes_ignore_the_type_guard(void) {
    /* PING must work whatever the sender thinks this device is - it is how a
     * controller rediscovers a device whose type it has wrong. */
    deliver(DeviceType::GARAGE_DOOR, static_cast<uint8_t>(FnCommon::PING));
    TEST_ASSERT_EQUAL_INT((int)AckStatus::OK, (int)lastAckStatus());
}

static void test_device_refusal_is_reported_faithfully(void) {
    g_device_result = AckStatus::BAD_PARAMS;
    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS));
    TEST_ASSERT_EQUAL_INT((int)AckStatus::BAD_PARAMS, (int)lastAckStatus());
}

/* ─── Pairing and heartbeat ──────────────────────────────────────────────── */

static void test_unpaired_device_announces_on_tick(void) {
    DeviceIdentity::instance().factoryReset();
    PairingAgent::instance().begin();
    resetSent();

    TEST_ASSERT_TRUE(rt().isSeekingPairing());
    rt().tick();

    AnnouncementPacket a;
    TEST_ASSERT_TRUE(lastOf(PacketType::ANNOUNCE, &a, sizeof(a)));
    TEST_ASSERT_EQUAL_UINT16(UID_BROADCAST, a.uid);
    TEST_ASSERT_TRUE(a.pair_nonce != 0);
}

static void test_paired_device_heartbeats_instead(void) {
    resetSent();
    rt().tick();

    HeartbeatPacket h;
    TEST_ASSERT_TRUE(lastOf(PacketType::HEARTBEAT, &h, sizeof(h)));
    TEST_ASSERT_EQUAL_UINT16(SELF_UID, h.src_uid);
    /* Heartbeat carries the same payload as QUERY_STATE. */
    TEST_ASSERT_EQUAL_UINT8(6, h.status_len);
    TEST_ASSERT_EQUAL_UINT8(40, h.status_data[1]);
}

static void test_pair_command_is_accepted_and_reported(void) {
    DeviceIdentity::instance().factoryReset();
    PairingAgent::instance().begin();
    HeartbeatSender::instance().begin();
    HeartbeatSender::instance().setStatusProvider(fakeStatus);
    resetSent();

    uint8_t p[PAIR_PARAM_LEN];
    pairEncodeParams(p, 0x0250, 0x0300, PairingAgent::instance().nonce());
    deliver(DeviceType::LIGHT, static_cast<uint8_t>(FnCommon::PAIR_DEVICE), p, sizeof(p),
            UID_BROADCAST);

    TEST_ASSERT_EQUAL_UINT16(0x0250, DeviceIdentity::instance().uid());
    TEST_ASSERT_EQUAL_UINT16(0x0300, DeviceIdentity::instance().roomUid());

    /* Newly paired devices report at once rather than making the controller
     * wait a full heartbeat interval to see any state. */
    resetSent();
    rt().tick();
    HeartbeatPacket h;
    TEST_ASSERT_TRUE(lastOf(PacketType::HEARTBEAT, &h, sizeof(h)));
}

static void test_notify_state_changed_forces_a_beat(void) {
    rt().tick();
    resetSent();

    g_level = 90;
    rt().notifyStateChanged();
    rt().tick();

    HeartbeatPacket h;
    TEST_ASSERT_TRUE(lastOf(PacketType::HEARTBEAT, &h, sizeof(h)));
    TEST_ASSERT_EQUAL_UINT8(90, h.status_data[1]);
}

/* ─── Runner ─────────────────────────────────────────────────────────────── */

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_begin_requires_the_essentials);

    RUN_TEST(test_ping_is_handled_without_the_device);
    RUN_TEST(test_identify_calls_the_device_hook);
    RUN_TEST(test_query_state_replies_from_the_status_provider);
    RUN_TEST(test_wake_poll_and_suppression_reach_the_heartbeat);
    RUN_TEST(test_reboot_defers_rather_than_resetting_in_the_receive_path);
    RUN_TEST(test_a_reboot_writes_the_replay_marks_first);
    RUN_TEST(test_a_factory_reset_writes_the_replay_marks_first);
    RUN_TEST(test_factory_reset_unpairs_and_defers);

    RUN_TEST(test_device_codes_reach_the_device);
    RUN_TEST(test_wrong_device_type_is_refused);
    RUN_TEST(test_universal_codes_ignore_the_type_guard);
    RUN_TEST(test_device_refusal_is_reported_faithfully);

    RUN_TEST(test_unpaired_device_announces_on_tick);
    RUN_TEST(test_paired_device_heartbeats_instead);
    RUN_TEST(test_pair_command_is_accepted_and_reported);
    RUN_TEST(test_notify_state_changed_forces_a_beat);

    return UNITY_END();
}
