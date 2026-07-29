/**
 * Host-side Unity tests for the standalone room controller.
 *
 * Two properties matter most:
 *
 *   standalone works   Losing (or never having) a main controller must not
 *                      degrade the room. That is the whole product claim.
 *
 *   relaying is closed  A room controller must forward only for its own main,
 *                      to only its own devices. An open repeater would let a
 *                      neighbouring home's traffic reach these devices.
 */
#include <cstdio>
#include <cstring>

#include "unity.h"

#include "config_store.h"
#include "device_directory.h"
#include "device_identity.h"
#include "esp_timer.h"
#include "protocol.h"
#include "room_controller.h"
#include "room_directory.h"

extern "C" void test_time_set_us(int64_t us);
extern "C" void test_time_advance_us(int64_t us);

static DeviceDirectory& dir() {
    return DeviceDirectory::instance();
}
static RoomDirectory& rooms() {
    return RoomDirectory::instance();
}
static RoomControllerAgent& rc() {
    return RoomControllerAgent::instance();
}

static constexpr uint16_t SELF_UID  = 0x0100; /* this room controller */
static constexpr uint16_t MAIN_UID  = 0x0001;
static constexpr uint16_t LIGHT_UID = 0x0200; /* local */
static constexpr uint16_t OTHER_UID = 0x0300; /* in a different room */

/* ─── Capture transport ──────────────────────────────────────────────────── */

struct Frame {
    uint8_t data[PROTO_FRAME_MAX];
    size_t len;
};
static Frame g_sent[32];
static int g_sent_count;

static void resetSent() {
    g_sent_count = 0;
    std::memset(g_sent, 0, sizeof(g_sent));
}

static esp_err_t capture(const uint8_t* d, size_t l) {
    if (g_sent_count < 32) {
        Frame& f = g_sent[g_sent_count++];
        f.len    = (l < PROTO_FRAME_MAX) ? l : PROTO_FRAME_MAX;
        std::memcpy(f.data, d, f.len);
    }
    return ESP_OK;
}

static int countOf(PacketType want) {
    int n = 0;
    for (int i = 0; i < g_sent_count; i++) {
        PacketType t;
        if (protoInspect(g_sent[i].data, g_sent[i].len, &t) == ProtoParse::OK && t == want) {
            n++;
        }
    }
    return n;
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

/** A command from @p src to @p dst, as it would arrive over the air. */
static MessagePacket commandFrom(uint16_t src, uint16_t dst, uint8_t seq) {
    MessagePacket m;
    const uint8_t pct = 65;
    protoBuildMessage(m, src, dst, DeviceType::LIGHT, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS),
                      seq, &pct, 1);
    return m;
}

static void bootOnce() {
    static bool booted = false;
    if (booted)
        return;
    booted = true;

    ConfigStore::instance().begin();
    DeviceIdentity::instance().begin(DeviceType::ROOM_CONTROLLER, 0x0200, 1);
    DeviceIdentity::instance().setUid(SELF_UID);

    Protocol& p = Protocol::instance();
    p.begin();
    p.registerTransport(Transport::ESPNOW, capture,
                        [](const uint8_t*, const uint8_t* d, size_t l) { return capture(d, l); });
    p.setPeerLookup([](uint16_t uid, PeerRoute& out) { return dir().route(uid, out); });
    p.setForeignMessageHandler([](const MessagePacket& m, Transport v, const uint8_t* a) {
        return rc().onForeignMessage(m, v, a);
    });
    p.setForeignAckHandler([](const AckPacket& a, Transport v, const uint8_t* l) {
        return rc().onForeignAck(a, v, l);
    });
}

static uint16_t g_room;

void setUp(void) {
    test_time_set_us(1000000);
    bootOnce();
    test_config_reset();
    ConfigStore::instance().begin();
    DeviceIdentity::instance().begin(DeviceType::ROOM_CONTROLLER, 0x0200, 1);
    DeviceIdentity::instance().setUid(SELF_UID);
    DeviceIdentity::instance().setMainUid(UID_NONE);
    dir().begin();
    rooms().begin();
    dir().clear();
    rooms().clear();

    g_room = rooms().create("Kitchen");
    dir().add(LIGHT_UID, DeviceType::LIGHT, "Kitchen Light", g_room);
    dir().peerSeen(LIGHT_UID, Transport::ESPNOW, nullptr);

    const uint16_t elsewhere = rooms().create("Hall");
    dir().add(OTHER_UID, DeviceType::LIGHT, "Hall Light", elsewhere);
    dir().peerSeen(OTHER_UID, Transport::ESPNOW, nullptr);

    dir().add(MAIN_UID, DeviceType::MAIN_CONTROLLER, "Main");
    dir().peerSeen(MAIN_UID, Transport::ESPNOW, nullptr);

    rc().begin(g_room);
    resetSent();
}

void tearDown(void) {}

/* ─── Standalone ─────────────────────────────────────────────────────────── */

static void test_starts_standalone(void) {
    TEST_ASSERT_TRUE(rc().isStandalone());
    TEST_ASSERT_EQUAL_UINT16(UID_NONE, rc().mainUid());
    TEST_ASSERT_EQUAL_UINT16(g_room, rc().roomUid());
}

static void test_standalone_publishes_nothing(void) {
    /* There is nobody to tell. Not an error - it is the normal state. */
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, rc().publishDeviceList());
    TEST_ASSERT_EQUAL_INT(0, g_sent_count);
}

static void test_standalone_does_not_relay(void) {
    /* An unadopted controller must not carry traffic for anyone. */
    const MessagePacket m = commandFrom(MAIN_UID, LIGHT_UID, 7);
    TEST_ASSERT_FALSE(rc().onForeignMessage(m, Transport::ESPNOW, nullptr));
    TEST_ASSERT_EQUAL_INT(0, g_sent_count);
}

static void test_local_membership(void) {
    TEST_ASSERT_TRUE(rc().isLocalDevice(LIGHT_UID));
    TEST_ASSERT_FALSE(rc().isLocalDevice(OTHER_UID));
    TEST_ASSERT_FALSE(rc().isLocalDevice(UID_BROADCAST));
    TEST_ASSERT_EQUAL_UINT16(1, rc().localDeviceCount());
}

/* ─── Adoption ───────────────────────────────────────────────────────────── */

static void test_adopt_switches_mode_and_publishes(void) {
    TEST_ASSERT_EQUAL_INT(ESP_OK, rc().adoptMain(MAIN_UID));
    TEST_ASSERT_FALSE(rc().isStandalone());
    TEST_ASSERT_EQUAL_UINT16(MAIN_UID, rc().mainUid());

    /* Told the main what is here immediately, rather than waiting for the
     * next scheduled publish. */
    TEST_ASSERT_EQUAL_INT(1, countOf(PacketType::DEVICE_LIST));
    DeviceListPacket dl;
    TEST_ASSERT_TRUE(lastOf(PacketType::DEVICE_LIST, &dl, sizeof(dl)));
    TEST_ASSERT_EQUAL_UINT16(SELF_UID, dl.src_uid);
    TEST_ASSERT_EQUAL_UINT8(1, dl.total_count);
    TEST_ASSERT_EQUAL_UINT16(LIGHT_UID, dl.entries[0].uid);
}

static void test_adoption_is_idempotent(void) {
    rc().adoptMain(MAIN_UID);
    resetSent();
    TEST_ASSERT_EQUAL_INT(ESP_OK, rc().adoptMain(MAIN_UID));
    /* No second publish for a main we already answer to. */
    TEST_ASSERT_EQUAL_INT(0, countOf(PacketType::DEVICE_LIST));
}

static void test_adoption_survives_a_reboot(void) {
    rc().adoptMain(MAIN_UID);
    /* begin() again, as a reboot would. Relaying must resume at once rather
     * than after a discovery round. */
    rc().begin(g_room);
    TEST_ASSERT_FALSE(rc().isStandalone());
    TEST_ASSERT_EQUAL_UINT16(MAIN_UID, rc().mainUid());
}

static void test_release_returns_to_standalone(void) {
    rc().adoptMain(MAIN_UID);
    TEST_ASSERT_EQUAL_INT(ESP_OK, rc().releaseMain());
    TEST_ASSERT_TRUE(rc().isStandalone());
    TEST_ASSERT_EQUAL_UINT16(UID_NONE, rc().mainUid());
    /* The room is still the room. */
    TEST_ASSERT_EQUAL_UINT16(1, rc().localDeviceCount());
    TEST_ASSERT_TRUE(rc().isLocalDevice(LIGHT_UID));
}

static void test_adopt_rejects_a_reserved_uid(void) {
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, rc().adoptMain(UID_BROADCAST));
    TEST_ASSERT_TRUE(rc().isStandalone());
}

/* ─── Inventory ──────────────────────────────────────────────────────────── */

static void test_empty_room_still_publishes(void) {
    /* So the main learns the room exists and is empty, rather than assuming
     * it is unreachable. */
    dir().setRoom(LIGHT_UID, UID_NONE);
    rc().adoptMain(MAIN_UID);

    DeviceListPacket dl;
    TEST_ASSERT_TRUE(lastOf(PacketType::DEVICE_LIST, &dl, sizeof(dl)));
    TEST_ASSERT_EQUAL_UINT8(0, dl.total_count);
    TEST_ASSERT_EQUAL_UINT8(0, dl.entry_count);
}

static void test_a_full_room_publishes_completely(void) {
    /*
     * MAX_DEVICES_PER_ROOM and DEVICE_LIST_ENTRIES_MAX are both 32 today, so a
     * full inventory fits in exactly one frame and the fragmentation path is
     * currently unreachable. What must hold regardless is that a room at
     * capacity is published in full, with an accurate total.
     *
     * The gather is also capped at MAX_DEVICES_PER_ROOM, so even a directory
     * that somehow holds more (nothing in the normal pairing path allows it —
     * PairingManager checks RoomDirectory::hasSpace first) cannot overrun the
     * frame.
     */
    const uint16_t already = rc().localDeviceCount();
    for (uint16_t i = already; i < MAX_DEVICES_PER_ROOM; i++) {
        dir().add(static_cast<uint16_t>(0x0400 + i), DeviceType::LIGHT, "x", g_room);
    }
    TEST_ASSERT_EQUAL_UINT16(MAX_DEVICES_PER_ROOM, rc().localDeviceCount());

    rc().adoptMain(MAIN_UID);

    DeviceListPacket dl;
    TEST_ASSERT_TRUE(lastOf(PacketType::DEVICE_LIST, &dl, sizeof(dl)));
    TEST_ASSERT_EQUAL_UINT8(MAX_DEVICES_PER_ROOM, dl.total_count);
    TEST_ASSERT_TRUE(dl.entry_count <= DEVICE_LIST_ENTRIES_MAX);

    /* Every entry accounted for across however many fragments it took. */
    int published = 0;
    for (int i = 0; i < g_sent_count; i++) {
        PacketType t;
        if (protoInspect(g_sent[i].data, g_sent[i].len, &t) == ProtoParse::OK &&
            t == PacketType::DEVICE_LIST) {
            DeviceListPacket f;
            std::memcpy(&f, g_sent[i].data, sizeof(f));
            published += f.entry_count;
            /* Total is the same on every fragment, so a receiver can size its
             * table from the first one it sees. */
            TEST_ASSERT_EQUAL_UINT8(MAX_DEVICES_PER_ROOM, f.total_count);
        }
    }
    TEST_ASSERT_EQUAL_INT(MAX_DEVICES_PER_ROOM, published);
}

static void test_gather_caps_at_the_room_limit(void) {
    /* Defensive: even if something put more devices in a room than the limit
     * allows, the published frame must not overrun. */
    for (uint16_t i = 0; i < MAX_DEVICES_PER_ROOM + 10; i++) {
        dir().add(static_cast<uint16_t>(0x0500 + i), DeviceType::LIGHT, "x", g_room);
    }
    rc().adoptMain(MAIN_UID);

    DeviceListPacket dl;
    TEST_ASSERT_TRUE(lastOf(PacketType::DEVICE_LIST, &dl, sizeof(dl)));
    TEST_ASSERT_TRUE(dl.total_count <= MAX_DEVICES_PER_ROOM);
    TEST_ASSERT_TRUE(dl.entry_count <= DEVICE_LIST_ENTRIES_MAX);
}

static void test_periodic_republish(void) {
    rc().adoptMain(MAIN_UID);
    resetSent();

    rc().update();
    TEST_ASSERT_EQUAL_INT(0, countOf(PacketType::DEVICE_LIST));

    /* A main that rebooted, or was added later, converges without anyone
     * having to trigger it. */
    test_time_advance_us(static_cast<int64_t>(DEVICE_LIST_INTERVAL_MS) * 1000 + 1000);
    rc().update();
    TEST_ASSERT_EQUAL_INT(1, countOf(PacketType::DEVICE_LIST));
}

/* ─── Relaying ───────────────────────────────────────────────────────────── */

static void test_relays_for_the_main_to_a_local_device(void) {
    rc().adoptMain(MAIN_UID);
    resetSent();

    const MessagePacket m = commandFrom(MAIN_UID, LIGHT_UID, 42);
    TEST_ASSERT_TRUE(rc().onForeignMessage(m, Transport::ESPNOW, nullptr));

    MessagePacket fwd;
    TEST_ASSERT_TRUE(lastOf(PacketType::MESSAGE, &fwd, sizeof(fwd)));
    TEST_ASSERT_EQUAL_UINT16(LIGHT_UID, fwd.dst_uid);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), fwd.function_code);
    TEST_ASSERT_EQUAL_UINT8(65, fwd.params[0]);
    TEST_ASSERT_EQUAL_UINT8(1, rc().relaysInFlight());
    TEST_ASSERT_EQUAL_UINT32(1, rc().stats().relayed);
}

static void test_will_not_relay_to_a_device_in_another_room(void) {
    rc().adoptMain(MAIN_UID);
    resetSent();
    const MessagePacket m = commandFrom(MAIN_UID, OTHER_UID, 42);
    TEST_ASSERT_FALSE(rc().onForeignMessage(m, Transport::ESPNOW, nullptr));
    TEST_ASSERT_EQUAL_INT(0, g_sent_count);
}

static void test_will_not_relay_for_a_stranger(void) {
    /*
     * The security property. Relaying for whoever happens to be transmitting
     * would make this an open repeater, and a neighbouring home's traffic
     * could reach these devices.
     */
    rc().adoptMain(MAIN_UID);
    resetSent();
    const MessagePacket m = commandFrom(0x0999, LIGHT_UID, 42);
    TEST_ASSERT_FALSE(rc().onForeignMessage(m, Transport::ESPNOW, nullptr));
    TEST_ASSERT_EQUAL_INT(0, g_sent_count);
}

static void test_ack_is_relayed_back_with_the_device_as_source(void) {
    rc().adoptMain(MAIN_UID);
    const MessagePacket m = commandFrom(MAIN_UID, LIGHT_UID, 42);
    rc().onForeignMessage(m, Transport::ESPNOW, nullptr);
    resetSent();

    /* The light ACKs the main directly, because the forwarded frame kept the
     * original source. The main cannot hear it — hence the relay. */
    AckPacket from_light;
    protoBuildAck(from_light, LIGHT_UID, MAIN_UID, 42, AckStatus::OK);
    TEST_ASSERT_TRUE(rc().onForeignAck(from_light, Transport::ESPNOW, nullptr));

    AckPacket relayed;
    TEST_ASSERT_TRUE(lastOf(PacketType::ACK, &relayed, sizeof(relayed)));
    /*
     * src must still be the light. The main matches ACKs on the peer it
     * addressed, so rewriting it here would leave every relayed command
     * unmatched and timing out.
     */
    TEST_ASSERT_EQUAL_UINT16(LIGHT_UID, relayed.src_uid);
    TEST_ASSERT_EQUAL_UINT16(MAIN_UID, relayed.dst_uid);
    TEST_ASSERT_EQUAL_UINT8(42, relayed.seq_id);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AckStatus::OK), relayed.status);

    /* Slot released. */
    TEST_ASSERT_EQUAL_UINT8(0, rc().relaysInFlight());
    TEST_ASSERT_EQUAL_UINT32(1, rc().stats().relay_acks);
}

static void test_failure_status_is_relayed_faithfully(void) {
    rc().adoptMain(MAIN_UID);
    rc().onForeignMessage(commandFrom(MAIN_UID, LIGHT_UID, 9), Transport::ESPNOW, nullptr);
    resetSent();

    AckPacket busy;
    protoBuildAck(busy, LIGHT_UID, MAIN_UID, 9, AckStatus::BUSY);
    rc().onForeignAck(busy, Transport::ESPNOW, nullptr);

    AckPacket relayed;
    lastOf(PacketType::ACK, &relayed, sizeof(relayed));
    /* A relay that turned a refusal into an OK would be worse than no relay. */
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AckStatus::BUSY), relayed.status);
}

static void test_unmatched_ack_is_not_laundered(void) {
    rc().adoptMain(MAIN_UID);
    rc().onForeignMessage(commandFrom(MAIN_UID, LIGHT_UID, 42), Transport::ESPNOW, nullptr);
    resetSent();

    /* Right sequence, wrong device: must not be passed on as though it
     * answered the relayed command. */
    AckPacket wrong_src;
    protoBuildAck(wrong_src, OTHER_UID, MAIN_UID, 42, AckStatus::OK);
    TEST_ASSERT_FALSE(rc().onForeignAck(wrong_src, Transport::ESPNOW, nullptr));

    /* Right device, wrong sequence. */
    AckPacket wrong_seq;
    protoBuildAck(wrong_seq, LIGHT_UID, MAIN_UID, 43, AckStatus::OK);
    TEST_ASSERT_FALSE(rc().onForeignAck(wrong_seq, Transport::ESPNOW, nullptr));

    TEST_ASSERT_EQUAL_INT(0, countOf(PacketType::ACK));
    TEST_ASSERT_EQUAL_UINT8(1, rc().relaysInFlight());
}

static void test_relays_expire(void) {
    rc().adoptMain(MAIN_UID);
    rc().onForeignMessage(commandFrom(MAIN_UID, LIGHT_UID, 42), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(1, rc().relaysInFlight());

    test_time_advance_us(static_cast<int64_t>(RELAY_TIMEOUT_MS) * 1000 + 1000);
    rc().update();

    /* A device that never answers must not hold a slot forever. */
    TEST_ASSERT_EQUAL_UINT8(0, rc().relaysInFlight());
    TEST_ASSERT_EQUAL_UINT32(1, rc().stats().relay_timeouts);
}

static void test_relay_table_full_is_survivable(void) {
    rc().adoptMain(MAIN_UID);
    for (uint8_t i = 0; i < MAX_RELAYS; i++) {
        rc().onForeignMessage(commandFrom(MAIN_UID, LIGHT_UID, i), Transport::ESPNOW, nullptr);
    }
    TEST_ASSERT_EQUAL_UINT8(MAX_RELAYS, rc().relaysInFlight());

    /* Refused rather than overwriting a relay someone is waiting on. */
    TEST_ASSERT_FALSE(rc().onForeignMessage(commandFrom(MAIN_UID, LIGHT_UID, 99), Transport::ESPNOW,
                                            nullptr));
    TEST_ASSERT_EQUAL_UINT8(MAX_RELAYS, rc().relaysInFlight());
}

static void test_release_drops_relays_in_flight(void) {
    rc().adoptMain(MAIN_UID);
    rc().onForeignMessage(commandFrom(MAIN_UID, LIGHT_UID, 42), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(1, rc().relaysInFlight());

    /* They were on behalf of a main we no longer answer to. */
    rc().releaseMain();
    TEST_ASSERT_EQUAL_UINT8(0, rc().relaysInFlight());
}

/* ─── Runner ─────────────────────────────────────────────────────────────── */

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_starts_standalone);
    RUN_TEST(test_standalone_publishes_nothing);
    RUN_TEST(test_standalone_does_not_relay);
    RUN_TEST(test_local_membership);

    RUN_TEST(test_adopt_switches_mode_and_publishes);
    RUN_TEST(test_adoption_is_idempotent);
    RUN_TEST(test_adoption_survives_a_reboot);
    RUN_TEST(test_release_returns_to_standalone);
    RUN_TEST(test_adopt_rejects_a_reserved_uid);

    RUN_TEST(test_empty_room_still_publishes);
    RUN_TEST(test_a_full_room_publishes_completely);
    RUN_TEST(test_gather_caps_at_the_room_limit);
    RUN_TEST(test_periodic_republish);

    RUN_TEST(test_relays_for_the_main_to_a_local_device);
    RUN_TEST(test_will_not_relay_to_a_device_in_another_room);
    RUN_TEST(test_will_not_relay_for_a_stranger);
    RUN_TEST(test_ack_is_relayed_back_with_the_device_as_source);
    RUN_TEST(test_failure_status_is_relayed_faithfully);
    RUN_TEST(test_unmatched_ack_is_not_laundered);
    RUN_TEST(test_relays_expire);
    RUN_TEST(test_relay_table_full_is_survivable);
    RUN_TEST(test_release_drops_relays_in_flight);

    return UNITY_END();
}
