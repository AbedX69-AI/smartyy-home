/**
 * Host-side Unity tests for protocol v2 heartbeats.
 *
 * The behaviour under test is suppression: a device with nothing new to say
 * stops transmitting, and starts again the moment anything changes. Getting
 * that wrong in either direction is bad — too eager and the dashboard goes
 * stale, too reluctant and a battery sensor talks itself flat.
 *
 * The last beat before going quiet carries STATE_SUPPRESSED, which is what
 * stops the directory sweeping a deliberately silent device offline. Several
 * tests exist purely to pin that down.
 */
#include <cstdio>
#include <cstring>

#include "unity.h"

#include "config_store.h"
#include "device_directory.h"
#include "device_identity.h"
#include "esp_timer.h"
#include "heartbeat.h"
#include "protocol.h"

extern "C" void test_time_set_us(int64_t us);
extern "C" void test_time_advance_us(int64_t us);

static DeviceDirectory& dir() {
    return DeviceDirectory::instance();
}
static HeartbeatSender& hb() {
    return HeartbeatSender::instance();
}
static HeartbeatMonitor& mon() {
    return HeartbeatMonitor::instance();
}

/* ─── Capture transport ──────────────────────────────────────────────────── */

static HeartbeatPacket g_beats[32];
static int g_beat_count;
static MessagePacket g_last_msg;
static bool g_saw_msg;

static void resetCapture() {
    g_beat_count = 0;
    g_saw_msg    = false;
    std::memset(g_beats, 0, sizeof(g_beats));
}

static esp_err_t capture(const uint8_t* d, size_t l) {
    PacketType t;
    if (protoInspect(d, l, &t) != ProtoParse::OK) {
        return ESP_OK;
    }
    if (t == PacketType::HEARTBEAT && g_beat_count < 32) {
        std::memcpy(&g_beats[g_beat_count++], d, sizeof(HeartbeatPacket));
    } else if (t == PacketType::MESSAGE) {
        std::memcpy(&g_last_msg, d, sizeof(MessagePacket));
        g_saw_msg = true;
    }
    return ESP_OK;
}

/** Status the fake device reports; tests mutate this to simulate change. */
static uint8_t g_status[PROTO_PARAM_MAX];
static uint8_t g_status_len;

static void setStatus(uint8_t a, uint8_t b) {
    g_status[0]  = a;
    g_status[1]  = b;
    g_status_len = 2;
}

/** Advance past one heartbeat interval. */
static void advanceOneInterval() {
    test_time_advance_us(static_cast<int64_t>(HEARTBEAT_INTERVAL_MS) * 1000 + 1000);
}

static void bootOnce() {
    static bool booted = false;
    if (booted)
        return;
    booted = true;

    ConfigStore::instance().begin();
    DeviceIdentity::instance().begin(DeviceType::SENSOR, 0x0200, 1);
    DeviceIdentity::instance().setUid(0x0210);

    Protocol& p = Protocol::instance();
    p.begin();
    p.registerTransport(Transport::ESPNOW, capture,
                        [](const uint8_t*, const uint8_t* d, size_t l) { return capture(d, l); });
    p.setPeerLookup([](uint16_t uid, PeerRoute& out) { return dir().route(uid, out); });
}

void setUp(void) {
    test_time_set_us(1000000);
    bootOnce();
    test_config_reset();
    ConfigStore::instance().begin();
    DeviceIdentity::instance().begin(DeviceType::SENSOR, 0x0200, 1);
    DeviceIdentity::instance().setUid(0x0210);
    dir().begin();
    dir().clear();
    resetCapture();
    setStatus(1, 50);
    hb().begin();
    hb().setStatusProvider([](uint8_t* out, uint8_t max) -> uint8_t {
        const uint8_t n = (g_status_len < max) ? g_status_len : max;
        std::memcpy(out, g_status, n);
        return n;
    });
    mon().begin();
}

void tearDown(void) {}

/* ─── CRC ────────────────────────────────────────────────────────────────── */

static void test_crc32_matches_the_known_vector(void) {
    /* "123456789" -> 0xCBF43926 is the standard CRC-32 check value. Pinning it
     * means a future "optimisation" that changes the polynomial is caught. */
    const uint8_t v[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, hbCrc32(v, sizeof(v)));
}

static void test_crc32_distinguishes_payloads(void) {
    const uint8_t a[] = {1, 50};
    const uint8_t b[] = {1, 51};
    TEST_ASSERT_NOT_EQUAL(hbCrc32(a, 2), hbCrc32(b, 2));
    TEST_ASSERT_EQUAL_HEX32(hbCrc32(a, 2), hbCrc32(a, 2));
    /* Empty and null must not crash and must agree. */
    TEST_ASSERT_EQUAL_HEX32(hbCrc32(nullptr, 0), hbCrc32(a, 0));
}

/* ─── Sending ────────────────────────────────────────────────────────────── */

static void test_first_update_reports_immediately(void) {
    /* A device that has just booted should prove it is alive without waiting
     * two minutes. */
    TEST_ASSERT_TRUE(hb().update());
    TEST_ASSERT_EQUAL_INT(1, g_beat_count);
    TEST_ASSERT_EQUAL_UINT16(0x0210, g_beats[0].src_uid);
    TEST_ASSERT_EQUAL_UINT8(2, g_beats[0].status_len);
    TEST_ASSERT_EQUAL_UINT8(50, g_beats[0].status_data[1]);
}

static void test_no_beat_before_the_interval_elapses(void) {
    hb().update();
    resetCapture();
    test_time_advance_us(static_cast<int64_t>(HEARTBEAT_INTERVAL_MS) * 1000 - 1000);
    TEST_ASSERT_FALSE(hb().update());
    TEST_ASSERT_EQUAL_INT(0, g_beat_count);
}

static void test_unpaired_device_does_not_report(void) {
    /* It is announcing itself instead, and has no controller to report to. */
    DeviceIdentity::instance().factoryReset();
    resetCapture();
    TEST_ASSERT_FALSE(hb().update());
    TEST_ASSERT_EQUAL_INT(0, g_beat_count);
}

static void test_destination_prefers_the_room_controller(void) {
    DeviceIdentity& me = DeviceIdentity::instance();
    me.setMainUid(0x0001);
    me.setRoomUid(UID_NONE);
    TEST_ASSERT_EQUAL_UINT16(0x0001, hb().destination());

    /* The room controller is nearer and is the node that acts on the reading. */
    me.setRoomUid(0x0100);
    TEST_ASSERT_EQUAL_UINT16(0x0100, hb().destination());

    me.setRoomUid(UID_NONE);
    me.setMainUid(UID_NONE);
    TEST_ASSERT_EQUAL_UINT16(UID_BROADCAST, hb().destination());
}

/* ─── Suppression ────────────────────────────────────────────────────────── */

static void test_goes_quiet_after_the_threshold(void) {
    hb().update(); /* first beat */

    /* Identical status from here on. */
    for (int i = 0; i < HEARTBEAT_SUPPRESS_AFTER; i++) {
        advanceOneInterval();
        TEST_ASSERT_TRUE(hb().update());
    }
    TEST_ASSERT_TRUE(hb().isSuppressed());

    /* And now it stops transmitting entirely. */
    const int before = g_beat_count;
    for (int i = 0; i < 5; i++) {
        advanceOneInterval();
        TEST_ASSERT_FALSE(hb().update());
    }
    TEST_ASSERT_EQUAL_INT(before, g_beat_count);
}

static void test_last_beat_before_quiet_is_flagged(void) {
    /*
     * The critical detail. Without STATE_SUPPRESSED on the final beat, the
     * controller cannot distinguish "deliberately quiet" from "dead", and
     * sweepStale() would mark a healthy device offline.
     */
    hb().update();
    for (int i = 0; i < HEARTBEAT_SUPPRESS_AFTER; i++) {
        advanceOneInterval();
        hb().update();
    }

    const HeartbeatPacket& last = g_beats[g_beat_count - 1];
    TEST_ASSERT_TRUE((last.status_flags & STATE_SUPPRESSED) != 0);
    TEST_ASSERT_TRUE((last.status_flags & STATE_ONLINE) != 0);

    /* Earlier beats must not carry it. */
    TEST_ASSERT_FALSE((g_beats[0].status_flags & STATE_SUPPRESSED) != 0);
}

static void test_a_changed_status_resumes_immediately(void) {
    hb().update();
    for (int i = 0; i < HEARTBEAT_SUPPRESS_AFTER; i++) {
        advanceOneInterval();
        hb().update();
    }
    TEST_ASSERT_TRUE(hb().isSuppressed());
    resetCapture();

    /* The device is the thing that notices the change, so it cannot stay
     * quiet through one - no schedule wait, no controller round trip. */
    setStatus(1, 99);
    TEST_ASSERT_TRUE(hb().update());
    TEST_ASSERT_FALSE(hb().isSuppressed());
    TEST_ASSERT_EQUAL_INT(1, g_beat_count);
    TEST_ASSERT_EQUAL_UINT8(99, g_beats[0].status_data[1]);
    TEST_ASSERT_FALSE((g_beats[0].status_flags & STATE_SUPPRESSED) != 0);
}

static void test_counter_resets_on_change(void) {
    hb().update();
    advanceOneInterval();
    hb().update();
    advanceOneInterval();
    hb().update();
    TEST_ASSERT_EQUAL_UINT8(2, hb().identicalCount());

    setStatus(0, 10);
    hb().update();
    TEST_ASSERT_EQUAL_UINT8(0, hb().identicalCount());
}

static void test_notify_changed_forces_a_beat(void) {
    hb().update();
    resetCapture();

    /* No time has passed and the status is identical, but the caller says
     * something user-visible happened. */
    hb().notifyChanged();
    TEST_ASSERT_TRUE(hb().update());
    TEST_ASSERT_EQUAL_INT(1, g_beat_count);
}

static void test_wake_poll_resumes_a_quiet_device(void) {
    hb().update();
    for (int i = 0; i < HEARTBEAT_SUPPRESS_AFTER; i++) {
        advanceOneInterval();
        hb().update();
    }
    TEST_ASSERT_TRUE(hb().isSuppressed());
    resetCapture();

    hb().onWakePoll();
    TEST_ASSERT_FALSE(hb().isSuppressed());
    TEST_ASSERT_TRUE(hb().update());
    TEST_ASSERT_EQUAL_INT(1, g_beat_count);
}

static void test_controller_can_force_quiet_and_back(void) {
    hb().update();
    hb().onSuppressCommand();
    TEST_ASSERT_TRUE(hb().isSuppressed());
    resetCapture();

    advanceOneInterval();
    TEST_ASSERT_FALSE(hb().update());
    TEST_ASSERT_EQUAL_INT(0, g_beat_count);

    hb().onResumeCommand();
    TEST_ASSERT_TRUE(hb().update());
    TEST_ASSERT_EQUAL_INT(1, g_beat_count);
}

/* ─── Monitor ────────────────────────────────────────────────────────────── */

static void test_monitor_folds_beats_into_the_directory(void) {
    dir().add(0x0210, DeviceType::SENSOR, "Porch");
    TEST_ASSERT_FALSE(dir().find(0x0210)->isOnline());

    HeartbeatPacket p;
    const uint8_t st[2] = {1, 42};
    protoBuildHeartbeat(p, 0x0210, 0x0001, DeviceType::SENSOR, STATE_ONLINE, 1, st, 2);
    mon().onHeartbeat(p, Transport::LORA);

    const DeviceEntry* e = dir().find(0x0210);
    TEST_ASSERT_TRUE(e->isOnline());
    TEST_ASSERT_EQUAL_INT((int)Transport::LORA, (int)e->default_transport);
    TEST_ASSERT_EQUAL_UINT32(1, mon().received());
}

static void test_monitor_marks_a_quiet_device_and_the_sweep_spares_it(void) {
    /*
     * End to end: a device announces it is going quiet, and the directory
     * must then leave it alone rather than declaring it dead.
     */
    dir().add(0x0210, DeviceType::SENSOR, "Porch");

    HeartbeatPacket p;
    const uint8_t st[2] = {1, 42};
    protoBuildHeartbeat(p, 0x0210, 0x0001, DeviceType::SENSOR, STATE_ONLINE | STATE_SUPPRESSED, 1,
                        st, 2);
    mon().onHeartbeat(p, Transport::ESPNOW);

    TEST_ASSERT_TRUE(dir().find(0x0210)->isSuppressed());
    TEST_ASSERT_EQUAL_UINT16(1, mon().suppressedCount());

    test_time_advance_us(static_cast<int64_t>(DEVICE_OFFLINE_MS) * 1000 * 10);
    TEST_ASSERT_EQUAL_UINT16(0, dir().sweepStale());
    TEST_ASSERT_TRUE(dir().find(0x0210)->isOnline());
}

static void test_monitor_clears_suppression_when_a_device_speaks_again(void) {
    dir().add(0x0210, DeviceType::SENSOR, "Porch");
    HeartbeatPacket quiet;
    const uint8_t st[2] = {1, 42};
    protoBuildHeartbeat(quiet, 0x0210, 0x0001, DeviceType::SENSOR, STATE_ONLINE | STATE_SUPPRESSED,
                        1, st, 2);
    mon().onHeartbeat(quiet, Transport::ESPNOW);
    TEST_ASSERT_TRUE(dir().find(0x0210)->isSuppressed());

    HeartbeatPacket loud;
    const uint8_t st2[2] = {1, 43};
    protoBuildHeartbeat(loud, 0x0210, 0x0001, DeviceType::SENSOR, STATE_ONLINE, 2, st2, 2);
    mon().onHeartbeat(loud, Transport::ESPNOW);
    TEST_ASSERT_FALSE(dir().find(0x0210)->isSuppressed());
}

static void test_wake_poll_is_broadcast_and_unsuppresses_everyone(void) {
    dir().add(0x0210, DeviceType::SENSOR, "A");
    dir().add(0x0211, DeviceType::LIGHT, "B");
    dir().setSuppressed(0x0210, true);
    dir().setSuppressed(0x0211, true);
    TEST_ASSERT_EQUAL_UINT16(2, mon().suppressedCount());
    resetCapture();

    TEST_ASSERT_EQUAL_INT(ESP_OK, mon().pollAll());
    TEST_ASSERT_TRUE(g_saw_msg);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnCommon::WAKE_POLL), g_last_msg.function_code);
    /* Broadcast: one frame, not one per device. */
    TEST_ASSERT_EQUAL_UINT16(UID_BROADCAST, g_last_msg.dst_uid);
    TEST_ASSERT_EQUAL_UINT16(0, mon().suppressedCount());
}

static void test_monitor_observer_sees_the_payload(void) {
    static uint16_t seen_uid = 0;
    static uint8_t seen_val  = 0;
    mon().setObserver([](uint16_t uid, DeviceType, const uint8_t* s, uint8_t len) {
        seen_uid = uid;
        if (len >= 2)
            seen_val = s[1];
    });

    dir().add(0x0210, DeviceType::SENSOR, "Porch");
    HeartbeatPacket p;
    const uint8_t st[2] = {1, 77};
    protoBuildHeartbeat(p, 0x0210, 0x0001, DeviceType::SENSOR, STATE_ONLINE, 1, st, 2);
    mon().onHeartbeat(p, Transport::ESPNOW);

    TEST_ASSERT_EQUAL_UINT16(0x0210, seen_uid);
    TEST_ASSERT_EQUAL_UINT8(77, seen_val);
    mon().setObserver(nullptr);
}

/* ─── Runner ─────────────────────────────────────────────────────────────── */

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_crc32_matches_the_known_vector);
    RUN_TEST(test_crc32_distinguishes_payloads);

    RUN_TEST(test_first_update_reports_immediately);
    RUN_TEST(test_no_beat_before_the_interval_elapses);
    RUN_TEST(test_unpaired_device_does_not_report);
    RUN_TEST(test_destination_prefers_the_room_controller);

    RUN_TEST(test_goes_quiet_after_the_threshold);
    RUN_TEST(test_last_beat_before_quiet_is_flagged);
    RUN_TEST(test_a_changed_status_resumes_immediately);
    RUN_TEST(test_counter_resets_on_change);
    RUN_TEST(test_notify_changed_forces_a_beat);
    RUN_TEST(test_wake_poll_resumes_a_quiet_device);
    RUN_TEST(test_controller_can_force_quiet_and_back);

    RUN_TEST(test_monitor_folds_beats_into_the_directory);
    RUN_TEST(test_monitor_marks_a_quiet_device_and_the_sweep_spares_it);
    RUN_TEST(test_monitor_clears_suppression_when_a_device_speaks_again);
    RUN_TEST(test_wake_poll_is_broadcast_and_unsuppresses_everyone);
    RUN_TEST(test_monitor_observer_sees_the_payload);

    return UNITY_END();
}
