/**
 * Host-side Unity tests for protocol v2 pairing.
 *
 * The case worth the most attention is two unpaired devices of the same type
 * being in range at once. PAIR_DEVICE has to be broadcast — an unpaired device
 * has no UID to unicast to — so without a discriminator both would take the
 * same UID and the network would have a duplicate before it started. The nonce
 * is what prevents that, and several tests here exist only to pin that down.
 */
#include <cstdio>
#include <cstring>

#include "unity.h"

#include "config_store.h"
#include "device_directory.h"
#include "device_identity.h"
#include "esp_timer.h"
#include "pairing.h"
#include "protocol.h"
#include "room_directory.h"

extern "C" int64_t test_time_next_epoch(void);
extern "C" void test_time_advance_us(int64_t us);

static DeviceDirectory& dir() {
    return DeviceDirectory::instance();
}
static PairingManager& pm() {
    return PairingManager::instance();
}
static PairingAgent& agent() {
    return PairingAgent::instance();
}

/* ─── Capture transport ──────────────────────────────────────────────────── */

struct Sent {
    uint8_t frame[PROTO_FRAME_MAX];
    size_t len;
};

static Sent g_sent[16];
static int g_sent_count;

static void resetSent() {
    g_sent_count = 0;
    std::memset(g_sent, 0, sizeof(g_sent));
}

static esp_err_t captureSend(const uint8_t* d, size_t l) {
    if (g_sent_count < 16) {
        Sent& s = g_sent[g_sent_count++];
        s.len   = (l < PROTO_FRAME_MAX) ? l : PROTO_FRAME_MAX;
        std::memcpy(s.frame, d, s.len);
    }
    return ESP_OK;
}

/** @return The last transmitted frame decoded as a MessagePacket. */
static bool lastMessage(MessagePacket& out) {
    for (int i = g_sent_count - 1; i >= 0; i--) {
        PacketType t;
        if (protoInspect(g_sent[i].frame, g_sent[i].len, &t) == ProtoParse::OK &&
            t == PacketType::MESSAGE) {
            std::memcpy(&out, g_sent[i].frame, sizeof(out));
            return true;
        }
    }
    return false;
}

/** @return The last transmitted frame decoded as an AnnouncementPacket. */
static bool lastAnnouncement(AnnouncementPacket& out) {
    for (int i = g_sent_count - 1; i >= 0; i--) {
        PacketType t;
        if (protoInspect(g_sent[i].frame, g_sent[i].len, &t) == ProtoParse::OK &&
            t == PacketType::ANNOUNCE) {
            std::memcpy(&out, g_sent[i].frame, sizeof(out));
            return true;
        }
    }
    return false;
}

/** Build the announcement an unpaired device of @p type would send. */
static AnnouncementPacket announceOf(DeviceType type, uint32_t nonce) {
    AnnouncementPacket a;
    protoBuildAnnouncement(a, UID_BROADCAST, type, TRANSPORT_MASK_ESPNOW, 0x0200, 1, STATE_PAIRING,
                           0, UID_NONE, nonce);
    return a;
}

static int g_candidate_calls;
static uint32_t g_candidate_nonce;
static int g_result_calls;
static bool g_result_ok;

static void bootOnce() {
    static bool booted = false;
    if (booted)
        return;
    booted = true;

    ConfigStore::instance().begin();
    DeviceIdentity::instance().begin(DeviceType::MAIN_CONTROLLER, 0x0200, 1);
    DeviceIdentity::instance().setUid(0x0001);

    Protocol& p = Protocol::instance();
    p.begin();
    p.registerTransport(
            Transport::ESPNOW, captureSend,
            [](const uint8_t*, const uint8_t* d, size_t l) { return captureSend(d, l); });
    p.setPeerLookup([](uint16_t uid, PeerRoute& out) { return dir().route(uid, out); });

    pm().setCandidateCallback([](const PairCandidate& c) {
        g_candidate_calls++;
        g_candidate_nonce = c.nonce;
    });
    pm().setResultCallback([](uint32_t, uint16_t, bool ok) {
        g_result_calls++;
        g_result_ok = ok;
    });
}

void setUp(void) {
    /*
     * Forward, never back. PairingAgent::begin() is idempotent by design — it
     * must not mint a new nonce if something calls it twice — so its announce
     * timer survives from one test to the next, and rewinding the clock would
     * leave that timer holding a timestamp in the future. See
     * test_time_next_epoch() in stubs/esp_stubs.c.
     */
    test_time_next_epoch();
    bootOnce();
    test_config_reset();
    ConfigStore::instance().begin();
    dir().begin();
    RoomDirectory::instance().begin();
    dir().clear();
    RoomDirectory::instance().clear();
    pm().begin();
    pm().clear();
    resetSent();
    g_candidate_calls = 0;
    g_candidate_nonce = 0;
    g_result_calls    = 0;
    g_result_ok       = false;
}

void tearDown(void) {}

/* ─── Payload encoding ───────────────────────────────────────────────────── */

static void test_pair_params_round_trip(void) {
    uint8_t p[PAIR_PARAM_LEN];
    pairEncodeParams(p, 0x0142, 0x0300, 0xDEADBEEF);

    uint16_t uid = 0, room = 0;
    uint32_t nonce = 0;
    TEST_ASSERT_TRUE(pairDecodeParams(p, sizeof(p), &uid, &room, &nonce));
    TEST_ASSERT_EQUAL_UINT16(0x0142, uid);
    TEST_ASSERT_EQUAL_UINT16(0x0300, room);
    TEST_ASSERT_EQUAL_UINT32(0xDEADBEEF, nonce);

    /* Fits inside a single frame's parameter space. */
    TEST_ASSERT_TRUE(PAIR_PARAM_LEN <= PROTO_PARAM_MAX);
}

static void test_pair_params_reject_short_payload(void) {
    uint8_t p[PAIR_PARAM_LEN] = {0};
    uint16_t uid;
    uint32_t nonce;
    TEST_ASSERT_FALSE(pairDecodeParams(p, PAIR_PARAM_LEN - 1, &uid, nullptr, &nonce));
    TEST_ASSERT_FALSE(pairDecodeParams(nullptr, PAIR_PARAM_LEN, &uid, nullptr, &nonce));
}

/* ─── Candidate queue ────────────────────────────────────────────────────── */

static void test_announcement_creates_a_candidate(void) {
    const AnnouncementPacket a = announceOf(DeviceType::LIGHT, 0xAAAA1111);
    pm().onAnnouncement(a, Transport::ESPNOW, nullptr);

    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
    TEST_ASSERT_EQUAL_INT(1, g_candidate_calls);
    TEST_ASSERT_EQUAL_UINT32(0xAAAA1111, g_candidate_nonce);

    const PairCandidate* c = pm().find(0xAAAA1111);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_INT((int)DeviceType::LIGHT, (int)c->type);
    TEST_ASSERT_EQUAL_UINT8(TRANSPORT_MASK_ESPNOW, c->supported_transports);
}

static void test_repeat_announcements_do_not_duplicate(void) {
    const AnnouncementPacket a = announceOf(DeviceType::LIGHT, 0xAAAA1111);
    pm().onAnnouncement(a, Transport::ESPNOW, nullptr);
    pm().onAnnouncement(a, Transport::ESPNOW, nullptr);
    pm().onAnnouncement(a, Transport::ESPNOW, nullptr);

    /* A device announces every few seconds; the queue must not grow, and the
     * UI must not be prompted again for a device it already listed. */
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
    TEST_ASSERT_EQUAL_INT(1, g_candidate_calls);
}

static void test_two_devices_get_two_candidates(void) {
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0x1111), Transport::ESPNOW, nullptr);
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0x2222), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(2, pm().pending());
    TEST_ASSERT_EQUAL_INT(2, g_candidate_calls);
}

static void test_paired_device_announcement_is_not_a_candidate(void) {
    dir().add(0x0142, DeviceType::LIGHT, "Known");

    AnnouncementPacket a;
    protoBuildAnnouncement(a, 0x0142, DeviceType::LIGHT,
                           TRANSPORT_MASK_ESPNOW | TRANSPORT_MASK_LORA, 0x0205, 2, STATE_ONLINE, 0,
                           UID_NONE, 0x9999);
    pm().onAnnouncement(a, Transport::ESPNOW, nullptr);

    /* Already paired: it refreshes the directory, it does not queue. */
    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());
    TEST_ASSERT_EQUAL_UINT16(0x0205, dir().find(0x0142)->fw_version);
}

static void test_announcement_without_a_nonce_is_refused(void) {
    /* Cannot be paired unambiguously, so queuing it would invite a duplicate
     * UID. Refusing is the safe failure. */
    AnnouncementPacket a = announceOf(DeviceType::LIGHT, 0);
    pm().onAnnouncement(a, Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());
}

static void test_queue_full_drops_the_newest(void) {
    for (uint32_t i = 1; i <= MAX_PAIRING_CANDIDATES; i++) {
        pm().onAnnouncement(announceOf(DeviceType::LIGHT, i), Transport::ESPNOW, nullptr);
    }
    TEST_ASSERT_EQUAL_UINT8(MAX_PAIRING_CANDIDATES, pm().pending());

    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0xFFFF), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(MAX_PAIRING_CANDIDATES, pm().pending());
    /* The ones already queued are what the user is looking at; keep them. */
    TEST_ASSERT_NOT_NULL(pm().find(1));
    TEST_ASSERT_NULL(pm().find(0xFFFF));
}

static void test_candidates_expire(void) {
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0x1234), Transport::ESPNOW, nullptr);

    test_time_advance_us(static_cast<int64_t>(PAIRING_CANDIDATE_TTL_MS) * 1000 - 1000);
    TEST_ASSERT_EQUAL_UINT8(0, pm().sweepExpired());
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());

    test_time_advance_us(2000);
    TEST_ASSERT_EQUAL_UINT8(1, pm().sweepExpired());
    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());
}

static void test_reappearing_device_refreshes_its_ttl(void) {
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0x1234), Transport::ESPNOW, nullptr);
    test_time_advance_us(static_cast<int64_t>(PAIRING_CANDIDATE_TTL_MS) * 1000 - 1000);
    /* Still announcing, so it must not be swept. */
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0x1234), Transport::ESPNOW, nullptr);
    test_time_advance_us(2000);
    TEST_ASSERT_EQUAL_UINT8(0, pm().sweepExpired());
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
}

/* ─── Accepting ──────────────────────────────────────────────────────────── */

static void test_accept_assigns_a_uid_and_broadcasts_it(void) {
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0xABCD0001), Transport::ESPNOW, nullptr);
    resetSent();

    TEST_ASSERT_EQUAL_INT(ESP_OK, pm().accept(0xABCD0001, UID_NONE, "Hall Light"));

    MessagePacket m;
    TEST_ASSERT_TRUE(lastMessage(m));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnCommon::PAIR_DEVICE), m.function_code);
    /* Broadcast: the device has no UID yet to unicast to. */
    TEST_ASSERT_EQUAL_UINT16(UID_BROADCAST, m.dst_uid);
    TEST_ASSERT_EQUAL_UINT8(PAIR_PARAM_LEN, m.param_len);

    uint16_t uid = 0, room = 0;
    uint32_t nonce = 0;
    TEST_ASSERT_TRUE(pairDecodeParams(m.params, m.param_len, &uid, &room, &nonce));
    /* The nonce must be echoed back, or the device cannot tell this is for it. */
    TEST_ASSERT_EQUAL_UINT32(0xABCD0001, nonce);
    TEST_ASSERT_TRUE(uidIsAssignable(uid));
    TEST_ASSERT_FALSE(uidIsController(uid));

    /* And it is in the directory under that UID. */
    const DeviceEntry* e = dir().find(uid);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_STRING("Hall Light", e->name);
    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());
    TEST_ASSERT_EQUAL_INT(1, g_result_calls);
    TEST_ASSERT_TRUE(g_result_ok);
}

static void test_accept_seeds_the_route_it_already_knows(void) {
    const uint8_t mac[6] = {0x02, 0, 0, 0, 0, 0xCC};
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0x5555), Transport::LORA, mac);
    TEST_ASSERT_EQUAL_INT(ESP_OK, pm().accept(0x5555));

    /* The first command must not have to rediscover the transport. */
    uint16_t uid = UID_BROADCAST;
    dir().forEach([&uid](const DeviceEntry& e) {
        uid = e.uid;
        return false;
    });

    PeerRoute r;
    TEST_ASSERT_TRUE(dir().route(uid, r));
    TEST_ASSERT_EQUAL_INT((int)Transport::LORA, (int)r.default_transport);
    TEST_ASSERT_TRUE(r.link_addr_valid);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(mac, r.link_addr, 6);
}

static void test_accept_honours_an_explicit_uid(void) {
    pm().onAnnouncement(announceOf(DeviceType::SENSOR, 0x7777), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_INT(ESP_OK, pm().accept(0x7777, UID_NONE, "S", 0x0242));
    TEST_ASSERT_NOT_NULL(dir().find(0x0242));
}

static void test_accept_refuses_a_uid_already_in_use(void) {
    dir().add(0x0242, DeviceType::LIGHT, "Existing");
    pm().onAnnouncement(announceOf(DeviceType::SENSOR, 0x7777), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, pm().accept(0x7777, UID_NONE, "S", 0x0242));
    /* Candidate survives so the user can retry with a different UID. */
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
}

static void test_accept_assigns_a_room(void) {
    const uint16_t kitchen = RoomDirectory::instance().create("Kitchen");
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0x8888), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_INT(ESP_OK, pm().accept(0x8888, kitchen, "Kitchen Light"));
    TEST_ASSERT_EQUAL_UINT16(1, RoomDirectory::instance().deviceCount(kitchen));
}

static void test_accept_refuses_when_the_room_is_full(void) {
    const uint16_t room = RoomDirectory::instance().create("Full");
    for (uint16_t i = 0; i < MAX_DEVICES_PER_ROOM; i++) {
        dir().add(static_cast<uint16_t>(UID_DEVICE_FIRST + 0x80 + i), DeviceType::LIGHT, "x", room);
    }
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0x9999), Transport::ESPNOW, nullptr);
    resetSent();

    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, pm().accept(0x9999, room));
    /* Refused before touching the radio - a half-done pairing is worse than
     * a clean refusal. */
    TEST_ASSERT_EQUAL_INT(0, g_sent_count);
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
}

static void test_accept_unknown_nonce(void) {
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, pm().accept(0xDEAD));
}

static void test_reject_removes_without_pairing(void) {
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0x1010), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_INT(ESP_OK, pm().reject(0x1010));
    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());
    TEST_ASSERT_EQUAL_UINT16(0, dir().count());
    TEST_ASSERT_EQUAL_INT(1, g_result_calls);
    TEST_ASSERT_FALSE(g_result_ok);

    /* "Not now", not "never" — it reappears when it announces again. */
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0x1010), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
}

/* ─── Device side: the nonce is what makes broadcast safe ────────────────── */

static void test_device_accepts_a_pair_command_for_its_own_nonce(void) {
    agent().begin();
    const uint32_t mine = agent().nonce();
    TEST_ASSERT_NOT_EQUAL(0, mine);

    uint8_t p[PAIR_PARAM_LEN];
    pairEncodeParams(p, 0x0150, 0x0300, mine);
    TEST_ASSERT_EQUAL_INT((int)AckStatus::OK,
                          (int)agent().handlePairCommand(UID_MAIN_CONTROLLER, p, sizeof(p)));

    DeviceIdentity& me = DeviceIdentity::instance();
    TEST_ASSERT_EQUAL_UINT16(0x0150, me.uid());
    TEST_ASSERT_EQUAL_UINT16(0x0300, me.roomUid());
}

static void test_device_records_who_paired_it(void) {
    /*
     * A device with no room sends its heartbeat to the main controller. If it
     * never learns that UID it broadcasts instead, and every node in range
     * pays to receive and discard the beat.
     */
    agent().begin();
    uint8_t p[PAIR_PARAM_LEN];
    pairEncodeParams(p, 0x0151, UID_NONE, agent().nonce());
    TEST_ASSERT_EQUAL_INT((int)AckStatus::OK, (int)agent().handlePairCommand(0x0007, p, sizeof(p)));
    TEST_ASSERT_EQUAL_UINT16(0x0007, DeviceIdentity::instance().mainUid());
}

static void test_device_ignores_a_non_controller_as_main(void) {
    /* Only a controller UID may claim to be in charge. */
    agent().begin();
    DeviceIdentity::instance().setMainUid(UID_NONE);

    uint8_t p[PAIR_PARAM_LEN];
    pairEncodeParams(p, 0x0152, UID_NONE, agent().nonce());
    TEST_ASSERT_EQUAL_INT((int)AckStatus::OK, (int)agent().handlePairCommand(0x0400, p, sizeof(p)));
    TEST_ASSERT_EQUAL_UINT16(UID_NONE, DeviceIdentity::instance().mainUid());
}

static void test_device_ignores_a_pair_command_for_another_nonce(void) {
    /*
     * The core safety property. Two unpaired lights hear the same broadcast;
     * only the addressed one may take the UID. Without this, both would claim
     * it and the network would carry a duplicate from the first minute.
     */
    agent().begin();
    const uint16_t before = DeviceIdentity::instance().uid();

    uint8_t p[PAIR_PARAM_LEN];
    pairEncodeParams(p, 0x0199, UID_NONE, agent().nonce() ^ 0xFFFFFFFFu);
    TEST_ASSERT_EQUAL_INT((int)AckStatus::UNAUTHORISED,
                          (int)agent().handlePairCommand(UID_MAIN_CONTROLLER, p, sizeof(p)));
    TEST_ASSERT_EQUAL_UINT16(before, DeviceIdentity::instance().uid());
}

static void test_device_rejects_a_reserved_uid(void) {
    agent().begin();
    uint8_t p[PAIR_PARAM_LEN];
    pairEncodeParams(p, UID_BROADCAST, UID_NONE, agent().nonce());
    TEST_ASSERT_EQUAL_INT((int)AckStatus::BAD_PARAMS,
                          (int)agent().handlePairCommand(UID_MAIN_CONTROLLER, p, sizeof(p)));
}

static void test_device_rejects_a_short_pair_command(void) {
    agent().begin();
    uint8_t p[PAIR_PARAM_LEN] = {0};
    TEST_ASSERT_EQUAL_INT((int)AckStatus::BAD_PARAMS,
                          (int)agent().handlePairCommand(UID_MAIN_CONTROLLER, p, 4));
}

/* ─── The device end: announcing until somebody answers ──────────────────
 *
 * A factory-fresh device announces itself on a timer until a controller pairs
 * it. Two things have to hold, and neither was covered: it announces at all,
 * and it does not announce faster than the interval — an unthrottled seeker
 * would sit on the channel, and several of them would drown out the traffic
 * of the house they are trying to join.
 *
 * These tests need a genuinely unpaired identity, which only factoryReset()
 * produces, so each rebuilds the singleton before asserting anything. A failed
 * assertion longjmps out; leaving the identity reset would break every test
 * after it.
 */

/** Wipe our identity so isSeeking() is true. Caller must restore. */
static void becomeUnpaired() {
    DeviceIdentity::instance().factoryReset();
    agent().begin(); /* no-op if a previous test already started it */
    resetSent();
}

static void restoreIdentity() {
    DeviceIdentity::instance().setUid(0x0001);
}

static int announcementsSent() {
    int n = 0;
    for (int i = 0; i < g_sent_count; i++) {
        PacketType t;
        if (protoInspect(g_sent[i].frame, g_sent[i].len, &t) == ProtoParse::OK &&
            t == PacketType::ANNOUNCE) {
            n++;
        }
    }
    return n;
}

static void test_an_unpaired_device_announces_on_its_first_update(void) {
    becomeUnpaired();
    const bool seeking   = agent().isSeeking();
    const uint32_t nonce = agent().nonce();

    agent().update();

    AnnouncementPacket pkt;
    const bool got = lastAnnouncement(pkt);
    const int n    = announcementsSent();
    restoreIdentity();

    TEST_ASSERT_TRUE(seeking);
    TEST_ASSERT_TRUE(got);
    TEST_ASSERT_EQUAL_INT(1, n);
    TEST_ASSERT_EQUAL_UINT8(STATE_PAIRING, pkt.state_flags);
    TEST_ASSERT_EQUAL_UINT32(nonce, pkt.pair_nonce);
}

static void test_a_seeking_device_does_not_announce_faster_than_the_interval(void) {
    becomeUnpaired();

    agent().update();
    const int after_first = announcementsSent();

    agent().update(); /* same instant */
    const int after_immediate_retry = announcementsSent();

    test_time_advance_us(static_cast<int64_t>(PAIRING_ANNOUNCE_INTERVAL_MS) * 1000 - 1000);
    agent().update(); /* one millisecond early */
    const int after_just_early = announcementsSent();

    test_time_advance_us(2000); /* now past due */
    agent().update();
    const int after_due = announcementsSent();

    restoreIdentity();

    TEST_ASSERT_EQUAL_INT(1, after_first);
    TEST_ASSERT_EQUAL_INT(1, after_immediate_retry);
    TEST_ASSERT_EQUAL_INT(1, after_just_early);
    TEST_ASSERT_EQUAL_INT(2, after_due);
}

static void test_a_paired_device_stops_announcing(void) {
    /* The whole loop is gated on isSeeking(); once a UID lands, it goes quiet
     * even though update() keeps being called from the main loop. */
    becomeUnpaired();
    agent().update();
    const int while_seeking = announcementsSent();

    restoreIdentity(); /* a controller just assigned us a UID */
    const bool still_seeking = agent().isSeeking();
    resetSent();
    test_time_advance_us(static_cast<int64_t>(PAIRING_ANNOUNCE_INTERVAL_MS) * 10000);
    agent().update();
    const int while_paired = announcementsSent();

    TEST_ASSERT_EQUAL_INT(1, while_seeking);
    TEST_ASSERT_FALSE(still_seeking);
    TEST_ASSERT_EQUAL_INT(0, while_paired);
}

/* ─── Walking the candidate list ─────────────────────────────────────────── */

static void test_for_each_visits_every_candidate(void) {
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0xAAAA1111), Transport::ESPNOW, nullptr);
    pm().onAnnouncement(announceOf(DeviceType::SENSOR, 0xBBBB2222), Transport::ESPNOW, nullptr);

    int seen = 0;
    pm().forEach([&](const PairCandidate&) {
        seen++;
        return true;
    });
    TEST_ASSERT_EQUAL_INT(2, seen);
}

static void test_for_each_stops_when_the_callback_says_so(void) {
    /* Returning false is how the UI stops after filling a screen. */
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0xAAAA1111), Transport::ESPNOW, nullptr);
    pm().onAnnouncement(announceOf(DeviceType::SENSOR, 0xBBBB2222), Transport::ESPNOW, nullptr);

    int seen = 0;
    pm().forEach([&](const PairCandidate&) {
        seen++;
        return false;
    });
    TEST_ASSERT_EQUAL_INT(1, seen);
}

static void test_for_each_tolerates_a_null_callback(void) {
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0xAAAA1111), Transport::ESPNOW, nullptr);
    pm().forEach(nullptr); /* must not dereference it */
}

/* ─── The install code ───────────────────────────────────────────────────
 *
 * Pairing used to be confirmed but not authenticated: the nonce identified a
 * candidate and proved nothing, so anything in radio range during the window
 * could be put in front of the user. Somebody installing a light will press
 * yes on the light-shaped thing that just appeared.
 *
 * The install code closes the silent half of that. It does not replace the
 * accept button; it decides what is allowed to reach it.
 */

static const char* HOUSE_CODE = "kitchen-brick-lamp";
static const char* OTHER_CODE = "somebody-elses-code";

/** An announcement carrying a proof computed with @p code. */
static AnnouncementPacket announceWithCode(DeviceType type, uint32_t nonce, const char* code) {
    uint8_t proof[PAIR_PROOF_LEN];
    pairComputeProof(code, nonce, static_cast<uint8_t>(type), 0x0200, 1, proof);

    AnnouncementPacket a;
    protoBuildAnnouncement(a, UID_BROADCAST, type, TRANSPORT_MASK_ESPNOW, 0x0200, 1, STATE_PAIRING,
                           0, UID_NONE, nonce, proof);
    return a;
}

static void test_without_a_code_everything_still_pairs(void) {
    /* The behaviour every already-installed house has. Turning this into a
     * hard failure would brick pairing for devices flashed before the code
     * existed. */
    TEST_ASSERT_FALSE(pm().requiresProof());
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0xAAAA1111), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
}

static void test_without_a_code_nothing_claims_to_be_verified(void) {
    /* Absence of a check is not evidence. A UI that showed a green tick here
     * would be lying, and the tick is the whole point. */
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0xAAAA1111), Transport::ESPNOW, nullptr);
    const PairCandidate* c = pm().find(0xAAAA1111);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_FALSE(c->authenticated);
}

static void test_a_matching_proof_is_accepted_and_marked(void) {
    TEST_ASSERT_EQUAL_INT(ESP_OK, pm().setInstallCode(HOUSE_CODE));
    TEST_ASSERT_TRUE(pm().requiresProof());

    pm().onAnnouncement(announceWithCode(DeviceType::LIGHT, 0xAAAA1111, HOUSE_CODE),
                        Transport::ESPNOW, nullptr);

    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
    const PairCandidate* c = pm().find(0xAAAA1111);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_TRUE(c->authenticated);
    pm().setInstallCode(nullptr);
}

static void test_a_device_with_the_wrong_code_never_reaches_the_user(void) {
    /* The headline case: the neighbour's light, or an attacker's. */
    pm().setInstallCode(HOUSE_CODE);
    /* The counter is a lifetime total across the whole run, not per test, so
     * measure the change rather than the value. */
    const uint32_t before = pm().rejectedForProof();

    pm().onAnnouncement(announceWithCode(DeviceType::LIGHT, 0xBBBB2222, OTHER_CODE),
                        Transport::ESPNOW, nullptr);

    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());
    TEST_ASSERT_NULL(pm().find(0xBBBB2222));
    TEST_ASSERT_EQUAL_INT(0, g_candidate_calls); /* the UI was never told */
    TEST_ASSERT_EQUAL_UINT32(1, pm().rejectedForProof() - before);
    pm().setInstallCode(nullptr);
}

static void test_a_device_with_no_proof_at_all_is_dropped(void) {
    /* An older device, or something that simply did not bother. */
    pm().setInstallCode(HOUSE_CODE);
    const uint32_t before = pm().rejectedForProof();

    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0xCCCC3333), Transport::ESPNOW, nullptr);

    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());
    TEST_ASSERT_EQUAL_UINT32(1, pm().rejectedForProof() - before);
    pm().setInstallCode(nullptr);
}

static void test_claiming_to_have_a_proof_is_not_having_one(void) {
    /* The flag says "look in reserved"; it is not itself the credential. */
    pm().setInstallCode(HOUSE_CODE);

    AnnouncementPacket a = announceOf(DeviceType::LIGHT, 0xDDDD4444);
    a.state_flags |= STATE_HAS_PROOF; /* lying */
    std::memset(a.reserved, 0, sizeof(a.reserved));
    pm().onAnnouncement(a, Transport::ESPNOW, nullptr);

    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());
    pm().setInstallCode(nullptr);
}

static void test_a_proof_cannot_be_moved_to_a_different_device_type(void) {
    /*
     * A tag overheard from a light must not let something be queued as a lock.
     * The two get very different commands, and a user who accepts "a new lock"
     * is expecting the lock they just fitted.
     */
    pm().setInstallCode(HOUSE_CODE);

    const AnnouncementPacket light = announceWithCode(DeviceType::LIGHT, 0xEEEE5555, HOUSE_CODE);
    AnnouncementPacket forged      = light;
    forged.device_type             = static_cast<uint8_t>(DeviceType::LOCK);

    pm().onAnnouncement(forged, Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());

    /* The unmodified one still works, so the rejection was the type change
     * and not something incidental about the packet. */
    pm().onAnnouncement(light, Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
    pm().setInstallCode(nullptr);
}

static void test_a_proof_cannot_be_moved_to_a_different_nonce(void) {
    pm().setInstallCode(HOUSE_CODE);

    AnnouncementPacket a = announceWithCode(DeviceType::LIGHT, 0x11112222, HOUSE_CODE);
    a.pair_nonce         = 0x33334444; /* same tag, new identity */

    pm().onAnnouncement(a, Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());
    pm().setInstallCode(nullptr);
}

static void test_clearing_the_code_returns_to_open_pairing(void) {
    pm().setInstallCode(HOUSE_CODE);
    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0xAAAA1111), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());

    TEST_ASSERT_EQUAL_INT(ESP_OK, pm().setInstallCode(nullptr));
    TEST_ASSERT_FALSE(pm().requiresProof());

    pm().onAnnouncement(announceOf(DeviceType::LIGHT, 0xAAAA1111), Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
}

static void test_the_controller_refuses_a_weak_code(void) {
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, pm().setInstallCode("short"));
    TEST_ASSERT_FALSE(pm().requiresProof()); /* and did not half-apply it */

    char too_long[INSTALL_CODE_MAX + 8];
    std::memset(too_long, 'x', sizeof(too_long) - 1);
    too_long[sizeof(too_long) - 1] = '\0';
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, pm().setInstallCode(too_long));
    TEST_ASSERT_FALSE(pm().requiresProof());
}

static void test_a_rejected_code_does_not_replace_the_working_one(void) {
    /* Fat-fingering a new code must not silently disable the check. */
    pm().setInstallCode(HOUSE_CODE);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, pm().setInstallCode("abc"));
    TEST_ASSERT_TRUE(pm().requiresProof());

    pm().onAnnouncement(announceWithCode(DeviceType::LIGHT, 0xAAAA1111, HOUSE_CODE),
                        Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
    pm().setInstallCode(nullptr);
}

static void test_the_code_survives_a_restart(void) {
    /* It lives in NVS; a controller that forgot it on reboot would fail open,
     * which is the failure mode that matters. */
    pm().setInstallCode(HOUSE_CODE);
    pm().clear();

    PairingManager& fresh = pm();
    TEST_ASSERT_EQUAL_INT(ESP_OK, fresh.begin());
    TEST_ASSERT_TRUE(fresh.requiresProof());

    fresh.onAnnouncement(announceWithCode(DeviceType::LIGHT, 0xAAAA1111, HOUSE_CODE),
                         Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(1, fresh.pending());
    pm().setInstallCode(nullptr);
}

static void test_a_refusal_is_distinguishable_from_an_empty_room(void) {
    /*
     * The UI question. With a code set, a device holding the wrong one is
     * dropped before it becomes a candidate, so pending() is zero — exactly as
     * it is when nothing is powered on. If the controller cannot tell those
     * apart it shows the same "nothing found" for both, and the user goes off
     * to power-cycle a light that is working perfectly.
     */
    pm().setInstallCode(HOUSE_CODE);
    TEST_ASSERT_FALSE(pm().rejectedProofRecently()); /* quiet room */

    pm().onAnnouncement(announceWithCode(DeviceType::LIGHT, 0xBBBB2222, OTHER_CODE),
                        Transport::ESPNOW, nullptr);

    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());     /* still nothing to accept */
    TEST_ASSERT_TRUE(pm().rejectedProofRecently()); /* but not for want of trying */
    pm().setInstallCode(nullptr);
}

static void test_an_old_refusal_stops_being_reported(void) {
    /* It should say "I heard something just now", not "I heard something once,
     * last Tuesday". The window is the candidate TTL, so a refusal ages out at
     * the same rate a good candidate would have. */
    pm().setInstallCode(HOUSE_CODE);
    pm().onAnnouncement(announceWithCode(DeviceType::LIGHT, 0xBBBB2222, OTHER_CODE),
                        Transport::ESPNOW, nullptr);
    TEST_ASSERT_TRUE(pm().rejectedProofRecently());

    test_time_advance_us(static_cast<int64_t>(PAIRING_CANDIDATE_TTL_MS) * 1000 - 1000);
    TEST_ASSERT_TRUE(pm().rejectedProofRecently()); /* just inside */

    test_time_advance_us(2000);
    TEST_ASSERT_FALSE(pm().rejectedProofRecently()); /* and now past it */
    pm().setInstallCode(nullptr);
}

static void test_a_good_device_does_not_look_like_a_refusal(void) {
    pm().setInstallCode(HOUSE_CODE);
    pm().onAnnouncement(announceWithCode(DeviceType::LIGHT, 0xAAAA1111, HOUSE_CODE),
                        Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
    TEST_ASSERT_FALSE(pm().rejectedProofRecently());
    pm().setInstallCode(nullptr);
}

/* ─── Both halves agreeing ───────────────────────────────────────────────
 *
 * The tests above build announcements the way the controller expects them.
 * These take what the device actually transmits and feed it to the controller,
 * which is the only thing that proves the two sides derive the same tag.
 */

static bool lastAnnouncementFrame(AnnouncementPacket& out) {
    return lastAnnouncement(out);
}

static void test_a_device_and_controller_sharing_a_code_pair(void) {
    DeviceIdentity& me = DeviceIdentity::instance();
    me.factoryReset();
    agent().begin();
    TEST_ASSERT_EQUAL_INT(ESP_OK, agent().setInstallCode(HOUSE_CODE));
    resetSent();

    agent().update();
    AnnouncementPacket sent;
    const bool got = lastAnnouncementFrame(sent);

    me.setUid(0x0001); /* restore before any assertion can longjmp out */

    TEST_ASSERT_TRUE(got);
    TEST_ASSERT_TRUE((sent.state_flags & STATE_HAS_PROOF) != 0);

    pm().setInstallCode(HOUSE_CODE);
    pm().onAnnouncement(sent, Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(1, pm().pending());
    const PairCandidate* c = pm().find(sent.pair_nonce);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_TRUE(c->authenticated);

    pm().setInstallCode(nullptr);
    agent().setInstallCode(nullptr);
}

static void test_a_device_from_another_house_does_not_pair(void) {
    DeviceIdentity& me = DeviceIdentity::instance();
    me.factoryReset();
    agent().begin();
    agent().setInstallCode(OTHER_CODE);
    resetSent();

    agent().update();
    AnnouncementPacket sent;
    const bool got = lastAnnouncementFrame(sent);

    me.setUid(0x0001);

    TEST_ASSERT_TRUE(got);

    pm().setInstallCode(HOUSE_CODE);
    pm().onAnnouncement(sent, Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT8(0, pm().pending());
    TEST_ASSERT_EQUAL_INT(0, g_candidate_calls);

    pm().setInstallCode(nullptr);
    agent().setInstallCode(nullptr);
}

static void test_a_device_with_no_code_announces_without_a_proof(void) {
    DeviceIdentity& me = DeviceIdentity::instance();
    me.factoryReset();
    agent().begin();
    agent().setInstallCode(nullptr);
    resetSent();

    agent().update();
    AnnouncementPacket sent;
    const bool got = lastAnnouncementFrame(sent);

    me.setUid(0x0001);

    TEST_ASSERT_TRUE(got);
    TEST_ASSERT_EQUAL_INT(0, sent.state_flags & STATE_HAS_PROOF);
    TEST_ASSERT_FALSE(agent().hasInstallCode());
}

static void test_the_device_refuses_a_weak_code_too(void) {
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, agent().setInstallCode("nope"));
    TEST_ASSERT_FALSE(agent().hasInstallCode());
}

/* ─── Runner ─────────────────────────────────────────────────────────────── */

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_pair_params_round_trip);
    RUN_TEST(test_pair_params_reject_short_payload);

    RUN_TEST(test_announcement_creates_a_candidate);
    RUN_TEST(test_repeat_announcements_do_not_duplicate);
    RUN_TEST(test_two_devices_get_two_candidates);
    RUN_TEST(test_paired_device_announcement_is_not_a_candidate);
    RUN_TEST(test_announcement_without_a_nonce_is_refused);
    RUN_TEST(test_queue_full_drops_the_newest);
    RUN_TEST(test_candidates_expire);
    RUN_TEST(test_reappearing_device_refreshes_its_ttl);

    RUN_TEST(test_accept_assigns_a_uid_and_broadcasts_it);
    RUN_TEST(test_accept_seeds_the_route_it_already_knows);
    RUN_TEST(test_accept_honours_an_explicit_uid);
    RUN_TEST(test_accept_refuses_a_uid_already_in_use);
    RUN_TEST(test_accept_assigns_a_room);
    RUN_TEST(test_accept_refuses_when_the_room_is_full);
    RUN_TEST(test_accept_unknown_nonce);
    RUN_TEST(test_reject_removes_without_pairing);

    RUN_TEST(test_device_accepts_a_pair_command_for_its_own_nonce);
    RUN_TEST(test_device_records_who_paired_it);
    RUN_TEST(test_device_ignores_a_non_controller_as_main);
    RUN_TEST(test_device_ignores_a_pair_command_for_another_nonce);
    RUN_TEST(test_device_rejects_a_reserved_uid);
    RUN_TEST(test_device_rejects_a_short_pair_command);

    RUN_TEST(test_an_unpaired_device_announces_on_its_first_update);
    RUN_TEST(test_a_seeking_device_does_not_announce_faster_than_the_interval);
    RUN_TEST(test_a_paired_device_stops_announcing);
    RUN_TEST(test_for_each_visits_every_candidate);
    RUN_TEST(test_for_each_stops_when_the_callback_says_so);
    RUN_TEST(test_for_each_tolerates_a_null_callback);

    RUN_TEST(test_without_a_code_everything_still_pairs);
    RUN_TEST(test_without_a_code_nothing_claims_to_be_verified);
    RUN_TEST(test_a_matching_proof_is_accepted_and_marked);
    RUN_TEST(test_a_device_with_the_wrong_code_never_reaches_the_user);
    RUN_TEST(test_a_device_with_no_proof_at_all_is_dropped);
    RUN_TEST(test_claiming_to_have_a_proof_is_not_having_one);
    RUN_TEST(test_a_proof_cannot_be_moved_to_a_different_device_type);
    RUN_TEST(test_a_proof_cannot_be_moved_to_a_different_nonce);
    RUN_TEST(test_clearing_the_code_returns_to_open_pairing);
    RUN_TEST(test_the_controller_refuses_a_weak_code);
    RUN_TEST(test_a_rejected_code_does_not_replace_the_working_one);
    RUN_TEST(test_the_code_survives_a_restart);
    RUN_TEST(test_a_refusal_is_distinguishable_from_an_empty_room);
    RUN_TEST(test_an_old_refusal_stops_being_reported);
    RUN_TEST(test_a_good_device_does_not_look_like_a_refusal);
    RUN_TEST(test_a_device_and_controller_sharing_a_code_pair);
    RUN_TEST(test_a_device_from_another_house_does_not_pair);
    RUN_TEST(test_a_device_with_no_code_announces_without_a_proof);
    RUN_TEST(test_the_device_refuses_a_weak_code_too);

    return UNITY_END();
}
