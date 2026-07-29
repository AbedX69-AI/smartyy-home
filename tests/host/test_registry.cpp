/**
 * Host-side Unity tests for the v2 UID directories.
 *
 * Focus areas, in rough order of how likely each is to bite:
 *   - one-sided room membership stays consistent through deletes and moves
 *   - NVS round-trip keeps pairing data and discards observed state
 *   - staleness sweeping respects heartbeat suppression
 *   - UID allocation never hands out a reserved or in-use value
 */
#include <cstdio>
#include <cstring>

#include "unity.h"

#include "config_store.h"
#include "device_directory.h"
#include "esp_timer.h"
#include "room_directory.h"

/* The esp_timer stub exposes a manually driven clock. */
extern "C" void test_time_set_us(int64_t us);
extern "C" void test_time_advance_us(int64_t us);

static DeviceDirectory& dev()  { return DeviceDirectory::instance(); }
static RoomDirectory&   room() { return RoomDirectory::instance(); }

void setUp(void) {
    test_time_set_us(1000000);
    dev().begin();
    room().begin();
    dev().clear();
    room().clear();
}

void tearDown(void) {}

/* ─── Pairing ────────────────────────────────────────────────────────────── */

static void test_add_find_and_count(void) {
    TEST_ASSERT_EQUAL_INT(ESP_OK,
        dev().add(0x0142, DeviceType::LIGHT, "Kitchen Light"));
    TEST_ASSERT_EQUAL_UINT16(1, dev().count());

    const DeviceEntry* e = dev().find(0x0142);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_STRING("Kitchen Light", e->name);
    TEST_ASSERT_EQUAL_INT((int)DeviceType::LIGHT, (int)e->type);
    TEST_ASSERT_EQUAL_UINT16(UID_NONE, e->room_uid);
    /* A freshly paired device has not proved it is alive yet. */
    TEST_ASSERT_FALSE(e->isOnline());

    TEST_ASSERT_NULL(dev().find(0x9999));
}

static void test_reserved_uids_refused(void) {
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG,
        dev().add(UID_BROADCAST, DeviceType::LIGHT, "bad"));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG,
        dev().add(UID_NONE, DeviceType::LIGHT, "bad"));
    TEST_ASSERT_EQUAL_UINT16(0, dev().count());
}

static void test_add_is_idempotent_update(void) {
    dev().add(0x0142, DeviceType::LIGHT, "Old Name");
    dev().add(0x0142, DeviceType::LIGHT, "New Name");
    /* Same UID must update in place, not consume a second slot. */
    TEST_ASSERT_EQUAL_UINT16(1, dev().count());
    TEST_ASSERT_EQUAL_STRING("New Name", dev().find(0x0142)->name);
}

static void test_blank_name_gets_a_default(void) {
    dev().add(0x0155, DeviceType::SENSOR, "");
    TEST_ASSERT_EQUAL_STRING("SENSOR-0155", dev().find(0x0155)->name);
}

static void test_name_truncated_not_overflowed(void) {
    char long_name[REGISTRY_NAME_LEN * 2];
    std::memset(long_name, 'A', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';

    dev().add(0x0160, DeviceType::LIGHT, long_name);
    const DeviceEntry* e = dev().find(0x0160);
    TEST_ASSERT_EQUAL_UINT32(REGISTRY_NAME_LEN - 1, std::strlen(e->name));
}

static void test_remove(void) {
    dev().add(0x0142, DeviceType::LIGHT, "L");
    TEST_ASSERT_EQUAL_INT(ESP_OK, dev().remove(0x0142));
    TEST_ASSERT_EQUAL_UINT16(0, dev().count());
    TEST_ASSERT_NULL(dev().find(0x0142));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, dev().remove(0x0142));
}

static void test_uid_allocation_skips_controllers_and_duplicates(void) {
    const uint16_t first = dev().allocateUid();
    /* Must never hand out the controller range. */
    TEST_ASSERT_EQUAL_UINT16(UID_DEVICE_FIRST, first);
    TEST_ASSERT_FALSE(uidIsController(first));

    dev().add(first, DeviceType::LIGHT, "A");
    const uint16_t second = dev().allocateUid();
    TEST_ASSERT_NOT_EQUAL(first, second);

    dev().add(second, DeviceType::LIGHT, "B");
    const uint16_t third = dev().allocateUid();
    TEST_ASSERT_NOT_EQUAL(first, third);
    TEST_ASSERT_NOT_EQUAL(second, third);
}

/* ─── Routing ────────────────────────────────────────────────────────────── */

static void test_route_reports_learned_transport_and_mac(void) {
    dev().add(0x0142, DeviceType::LIGHT, "L");

    PeerRoute r;
    TEST_ASSERT_TRUE(dev().route(0x0142, r));
    TEST_ASSERT_FALSE(r.link_addr_valid);   /* nothing observed yet */

    const uint8_t mac[6] = {0x02, 0, 0, 0, 0, 0xBB};
    dev().peerSeen(0x0142, Transport::LORA, mac);

    TEST_ASSERT_TRUE(dev().route(0x0142, r));
    TEST_ASSERT_TRUE(r.link_addr_valid);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(mac, r.link_addr, 6);
    TEST_ASSERT_EQUAL_INT((int)Transport::LORA, (int)r.default_transport);
}

static void test_route_unknown_uid_fails(void) {
    PeerRoute r;
    TEST_ASSERT_FALSE(dev().route(0x0999, r));
}

static void test_peer_seen_ignores_unpaired_devices(void) {
    /* A neighbour's node in radio range must not silently join the home. */
    dev().peerSeen(0x0500, Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT16(0, dev().count());
    TEST_ASSERT_NULL(dev().find(0x0500));
}

static void test_announcement_updates_capabilities(void) {
    dev().add(0x0142, DeviceType::LIGHT, "L");

    AnnouncementPacket a;
    protoBuildAnnouncement(a, 0x0142, DeviceType::LIGHT,
                           TRANSPORT_MASK_ESPNOW | TRANSPORT_MASK_LORA,
                           0x0203, 2, STATE_ONLINE, 0, UID_NONE);
    dev().applyAnnouncement(a);

    const DeviceEntry* e = dev().find(0x0142);
    TEST_ASSERT_EQUAL_UINT8(TRANSPORT_MASK_ESPNOW | TRANSPORT_MASK_LORA,
                            e->supported_transports);
    TEST_ASSERT_EQUAL_UINT16(0x0203, e->fw_version);
    TEST_ASSERT_EQUAL_UINT8(2, e->hw_revision);

    /* Those capabilities must reach the protocol's routing. */
    PeerRoute r;
    dev().route(0x0142, r);
    TEST_ASSERT_EQUAL_UINT8(TRANSPORT_MASK_ESPNOW | TRANSPORT_MASK_LORA,
                            r.supported_transports);
}

/* ─── Liveness ───────────────────────────────────────────────────────────── */

static void test_sweep_marks_silent_devices_offline(void) {
    dev().add(0x0142, DeviceType::LIGHT, "L");
    dev().peerSeen(0x0142, Transport::ESPNOW, nullptr);
    TEST_ASSERT_TRUE(dev().find(0x0142)->isOnline());

    /* Just inside the window: still online. */
    test_time_advance_us(static_cast<int64_t>(DEVICE_OFFLINE_MS) * 1000 - 1000);
    TEST_ASSERT_EQUAL_UINT16(0, dev().sweepStale());
    TEST_ASSERT_TRUE(dev().find(0x0142)->isOnline());

    /* Past it: swept. */
    test_time_advance_us(2000);
    TEST_ASSERT_EQUAL_UINT16(1, dev().sweepStale());
    TEST_ASSERT_FALSE(dev().find(0x0142)->isOnline());

    /* Already offline devices are not counted again. */
    TEST_ASSERT_EQUAL_UINT16(0, dev().sweepStale());
}

static void test_suppressed_devices_are_never_swept(void) {
    /*
     * The whole point of heartbeat suppression is that a device with nothing
     * to report stops talking. Sweeping it offline for obeying that would
     * make the feature actively harmful.
     */
    dev().add(0x0142, DeviceType::LIGHT, "L");
    dev().peerSeen(0x0142, Transport::ESPNOW, nullptr);
    dev().setSuppressed(0x0142, true);

    test_time_advance_us(static_cast<int64_t>(DEVICE_OFFLINE_MS) * 1000 * 10);
    TEST_ASSERT_EQUAL_UINT16(0, dev().sweepStale());
    TEST_ASSERT_TRUE(dev().find(0x0142)->isOnline());

    /* Un-suppressing restarts the clock rather than instantly expiring it. */
    dev().setSuppressed(0x0142, false);
    TEST_ASSERT_EQUAL_UINT16(0, dev().sweepStale());
    TEST_ASSERT_TRUE(dev().find(0x0142)->isOnline());
}

static void test_heartbeat_preserves_suppression_flag(void) {
    /* Suppression is the controller's decision; a device must not be able to
     * clear it just by reporting its own status flags. */
    dev().add(0x0142, DeviceType::LIGHT, "L");
    dev().setSuppressed(0x0142, true);
    dev().applyHeartbeat(0x0142, STATE_ONLINE | STATE_LOW_BATTERY);

    const DeviceEntry* e = dev().find(0x0142);
    TEST_ASSERT_TRUE(e->isSuppressed());
    TEST_ASSERT_TRUE(e->isOnline());
    TEST_ASSERT_TRUE((e->state_flags & STATE_LOW_BATTERY) != 0);
}

static void test_online_count(void) {
    dev().add(0x0142, DeviceType::LIGHT, "A");
    dev().add(0x0143, DeviceType::LIGHT, "B");
    TEST_ASSERT_EQUAL_UINT16(0, dev().onlineCount());
    dev().peerSeen(0x0142, Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_UINT16(1, dev().onlineCount());
}

/* ─── Rooms ──────────────────────────────────────────────────────────────── */

static void test_create_and_find_room(void) {
    const uint16_t kitchen = room().create("Kitchen");
    TEST_ASSERT_NOT_EQUAL(UID_NONE, kitchen);
    TEST_ASSERT_EQUAL_UINT16(1, room().count());
    TEST_ASSERT_EQUAL_STRING("Kitchen", room().find(kitchen)->name);
    TEST_ASSERT_EQUAL_UINT16(kitchen, room().findByName("Kitchen")->uid);
    TEST_ASSERT_NULL(room().findByName("Nowhere"));
}

static void test_room_and_device_uids_never_collide(void) {
    const uint16_t a = room().create("A");
    dev().add(a + 1, DeviceType::LIGHT, "L");
    const uint16_t b = room().create("B");
    /* Must skip the UID the device took. */
    TEST_ASSERT_NOT_EQUAL(a, b);
    TEST_ASSERT_NOT_EQUAL(a + 1, b);
}

static void test_membership_is_queried_not_duplicated(void) {
    const uint16_t kitchen = room().create("Kitchen");
    dev().add(0x0142, DeviceType::LIGHT, "L1", kitchen);
    dev().add(0x0143, DeviceType::LIGHT, "L2", kitchen);
    dev().add(0x0144, DeviceType::LIGHT, "Elsewhere");

    TEST_ASSERT_EQUAL_UINT16(2, room().deviceCount(kitchen));

    int seen = 0;
    room().forEachDevice(kitchen, [&seen](const DeviceEntry&) {
        seen++;
        return true;
    });
    TEST_ASSERT_EQUAL_INT(2, seen);

    /* Moving a device is a single write, and the room view follows. */
    dev().setRoom(0x0143, UID_NONE);
    TEST_ASSERT_EQUAL_UINT16(1, room().deviceCount(kitchen));
}

static void test_deleting_a_room_unassigns_but_keeps_devices(void) {
    const uint16_t kitchen = room().create("Kitchen");
    dev().add(0x0142, DeviceType::LIGHT, "L1", kitchen);
    dev().add(0x0143, DeviceType::LIGHT, "L2", kitchen);

    TEST_ASSERT_EQUAL_INT(ESP_OK, room().remove(kitchen));

    /* Devices survive - losing a room must not cost the user its pairings. */
    TEST_ASSERT_EQUAL_UINT16(2, dev().count());
    TEST_ASSERT_EQUAL_UINT16(UID_NONE, dev().find(0x0142)->room_uid);
    TEST_ASSERT_EQUAL_UINT16(UID_NONE, dev().find(0x0143)->room_uid);
    TEST_ASSERT_EQUAL_UINT16(0, room().count());
}

static void test_duplicate_room_uid_rejected(void) {
    TEST_ASSERT_EQUAL_INT(ESP_OK, room().createWithUid(0x0300, "A"));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, room().createWithUid(0x0300, "B"));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, room().createWithUid(UID_NONE, "C"));
    TEST_ASSERT_EQUAL_UINT16(1, room().count());
}

static void test_room_capacity_guard(void) {
    const uint16_t r = room().create("Full");
    TEST_ASSERT_TRUE(room().hasSpace(r));
    for (uint16_t i = 0; i < MAX_DEVICES_PER_ROOM; i++) {
        dev().add(static_cast<uint16_t>(UID_DEVICE_FIRST + 0x40 + i),
                  DeviceType::LIGHT, "x", r);
    }
    TEST_ASSERT_EQUAL_UINT16(MAX_DEVICES_PER_ROOM, room().deviceCount(r));
    TEST_ASSERT_FALSE(room().hasSpace(r));
}

static void test_room_mode_fields_persist_in_ram(void) {
    const uint16_t r = room().create("Lounge");
    room().setCurrentMode(r, 0x0002);
    room().setDefaultMode(r, 0x0003);
    room().setController(r, 0x0010);

    const RoomEntry* e = room().find(r);
    TEST_ASSERT_EQUAL_UINT16(0x0002, e->current_mode);
    TEST_ASSERT_EQUAL_UINT16(0x0003, e->default_mode);
    TEST_ASSERT_EQUAL_UINT16(0x0010, e->controller_uid);
}

/* ─── Persistence ────────────────────────────────────────────────────────── */

static void test_devices_survive_a_reboot(void) {
    const uint16_t kitchen = room().create("Kitchen");
    dev().add(0x0142, DeviceType::LIGHT, "Kitchen Light", kitchen);
    dev().peerSeen(0x0142, Transport::LORA, nullptr);

    AnnouncementPacket a;
    protoBuildAnnouncement(a, 0x0142, DeviceType::LIGHT, TRANSPORT_MASK_LORA,
                           0x0105, 3, STATE_ONLINE, 0, kitchen);
    dev().applyAnnouncement(a);

    /* Reload from the store, as a reboot would. */
    dev().load();
    room().load();

    const DeviceEntry* e = dev().find(0x0142);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_STRING("Kitchen Light", e->name);
    TEST_ASSERT_EQUAL_UINT16(kitchen, e->room_uid);
    TEST_ASSERT_EQUAL_UINT16(0x0105, e->fw_version);
    TEST_ASSERT_EQUAL_UINT8(TRANSPORT_MASK_LORA, e->supported_transports);

    /* Observed state is deliberately NOT persisted: after a reboot the
     * controller has no evidence anything is still alive, and pretending
     * otherwise would show a dead device as online until the first sweep. */
    TEST_ASSERT_FALSE(e->isOnline());
    TEST_ASSERT_FALSE(e->link_addr_valid);

    TEST_ASSERT_EQUAL_STRING("Kitchen", room().find(kitchen)->name);
}

static void test_clear_wipes_both_ram_and_store(void) {
    dev().add(0x0142, DeviceType::LIGHT, "L");
    dev().clear();
    dev().load();
    TEST_ASSERT_EQUAL_UINT16(0, dev().count());
}

static void test_many_devices_round_trip(void) {
    /* Exercises the blob path at a realistic size rather than with one row. */
    const uint16_t n = 64;
    for (uint16_t i = 0; i < n; i++) {
        char name[REGISTRY_NAME_LEN];
        std::snprintf(name, sizeof(name), "dev-%u", i);
        TEST_ASSERT_EQUAL_INT(ESP_OK,
            dev().add(static_cast<uint16_t>(UID_DEVICE_FIRST + i),
                      DeviceType::OUTLET, name));
    }
    TEST_ASSERT_EQUAL_UINT16(n, dev().count());

    dev().load();
    TEST_ASSERT_EQUAL_UINT16(n, dev().count());
    TEST_ASSERT_EQUAL_STRING("dev-63",
        dev().find(static_cast<uint16_t>(UID_DEVICE_FIRST + 63))->name);
}

/* ─── Events ─────────────────────────────────────────────────────────────── */

static int g_added, g_removed, g_online, g_offline;

static void test_events_fire_on_transitions(void) {
    g_added = g_removed = g_online = g_offline = 0;
    dev().setEventCallback([](DirectoryEvent e, const DeviceEntry&) {
        switch (e) {
            case DirectoryEvent::ADDED:   g_added++;   break;
            case DirectoryEvent::REMOVED: g_removed++; break;
            case DirectoryEvent::ONLINE:  g_online++;  break;
            case DirectoryEvent::OFFLINE: g_offline++; break;
            case DirectoryEvent::UPDATED: break;
        }
    });

    dev().add(0x0142, DeviceType::LIGHT, "L");
    TEST_ASSERT_EQUAL_INT(1, g_added);

    dev().peerSeen(0x0142, Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_INT(1, g_online);
    /* Already-online traffic must not re-fire the transition. */
    dev().peerSeen(0x0142, Transport::ESPNOW, nullptr);
    TEST_ASSERT_EQUAL_INT(1, g_online);

    test_time_advance_us(static_cast<int64_t>(DEVICE_OFFLINE_MS) * 1000 + 1000);
    dev().sweepStale();
    TEST_ASSERT_EQUAL_INT(1, g_offline);

    dev().remove(0x0142);
    TEST_ASSERT_EQUAL_INT(1, g_removed);

    dev().setEventCallback(nullptr);
}

/* ─── Runner ─────────────────────────────────────────────────────────────── */

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_add_find_and_count);
    RUN_TEST(test_reserved_uids_refused);
    RUN_TEST(test_add_is_idempotent_update);
    RUN_TEST(test_blank_name_gets_a_default);
    RUN_TEST(test_name_truncated_not_overflowed);
    RUN_TEST(test_remove);
    RUN_TEST(test_uid_allocation_skips_controllers_and_duplicates);

    RUN_TEST(test_route_reports_learned_transport_and_mac);
    RUN_TEST(test_route_unknown_uid_fails);
    RUN_TEST(test_peer_seen_ignores_unpaired_devices);
    RUN_TEST(test_announcement_updates_capabilities);

    RUN_TEST(test_sweep_marks_silent_devices_offline);
    RUN_TEST(test_suppressed_devices_are_never_swept);
    RUN_TEST(test_heartbeat_preserves_suppression_flag);
    RUN_TEST(test_online_count);

    RUN_TEST(test_create_and_find_room);
    RUN_TEST(test_room_and_device_uids_never_collide);
    RUN_TEST(test_membership_is_queried_not_duplicated);
    RUN_TEST(test_deleting_a_room_unassigns_but_keeps_devices);
    RUN_TEST(test_duplicate_room_uid_rejected);
    RUN_TEST(test_room_capacity_guard);
    RUN_TEST(test_room_mode_fields_persist_in_ram);

    RUN_TEST(test_devices_survive_a_reboot);
    RUN_TEST(test_clear_wipes_both_ram_and_store);
    RUN_TEST(test_many_devices_round_trip);

    RUN_TEST(test_events_fire_on_transitions);

    return UNITY_END();
}
