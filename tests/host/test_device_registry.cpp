/**
 * Host-side Unity tests for DeviceRegistry (announcements, stale detection).
 * Uses the fake esp_timer clock to simulate time passing.
 */
#include <cstring>
#include <vector>
#include "unity.h"
#include "device_registry.h"
#include "esp_timer.h"

static const uint8_t SELF[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0xAA};

static std::vector<RegistryEvent> g_events;

static AnnouncementPacket make_announce(const uint8_t mac[6], DeviceRole role,
                                        const char* name, uint16_t flags = STATE_FLAG_ONLINE) {
    AnnouncementPacket p{};
    p.magic = 0x534D4854;   /* DEVICE_MAGIC "SMHT" */
    memcpy(p.mac, mac, 6);
    p.role = (uint8_t)role;
    p.transports = TRANSPORT_ESPNOW;
    p.fw_version = (2 << 8) | 0;
    p.state_flags = flags;
    strncpy(p.name, name, DEVICE_NAME_LEN - 1);
    return p;
}

static const uint8_t MAC_LIGHT[6]  = {0x11, 0x11, 0x11, 0x11, 0x11, 0x01};
static const uint8_t MAC_SENSOR[6] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x02};

void setUp(void) {
    g_events.clear();
    test_time_set_us(1000000);

    DeviceRegistry& reg = DeviceRegistry::instance();
    reg.clearDevices();
    DeviceIdentity me;
    me.role = DeviceRole::CONTROLLER;
    me.setName("Test Controller");
    reg.setSelf(me);
    reg.setEventCallback([](const RegistryEventInfo* info) {
        if (info) g_events.push_back(info->event);
    });
    reg.begin(5000, 30000);   /* heartbeat 5s, offline after 30s */
}

void tearDown(void) {
    DeviceRegistry::instance().stop();
}

static void test_announcement_packet_is_32_bytes(void) {
    TEST_ASSERT_EQUAL_UINT(32, sizeof(AnnouncementPacket));
}

static void test_new_device_joins(void) {
    AnnouncementPacket a = make_announce(MAC_LIGHT, DeviceRole::LIGHT, "Test Light");
    esp_err_t err = DeviceRegistry::instance().processAnnouncement((uint8_t*)&a, sizeof(a));
    TEST_ASSERT_EQUAL_INT(ESP_OK, err);

    const DeviceEntry* d = DeviceRegistry::instance().findByMAC(MAC_LIGHT);
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_TRUE(d->online);
    TEST_ASSERT_EQUAL_STRING("Test Light", d->name);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DeviceRole::LIGHT, (uint8_t)d->role);
    TEST_ASSERT_EQUAL_INT(1, (int)g_events.size());
    TEST_ASSERT_TRUE(g_events[0] == RegistryEvent::DEVICE_JOINED);
}

static void test_find_by_role_and_name(void) {
    AnnouncementPacket a = make_announce(MAC_LIGHT, DeviceRole::LIGHT, "Kitchen Light");
    AnnouncementPacket b = make_announce(MAC_SENSOR, DeviceRole::SENSOR, "Temp Sensor");
    DeviceRegistry::instance().processAnnouncement((uint8_t*)&a, sizeof(a));
    DeviceRegistry::instance().processAnnouncement((uint8_t*)&b, sizeof(b));

    TEST_ASSERT_NOT_NULL(DeviceRegistry::instance().findByRole(DeviceRole::SENSOR));
    TEST_ASSERT_NOT_NULL(DeviceRegistry::instance().findByName("Kitchen"));
    TEST_ASSERT_NULL(DeviceRegistry::instance().findByRole(DeviceRole::GARAGE));
    TEST_ASSERT_EQUAL_UINT8(2, DeviceRegistry::instance().getOnlineCount());
}

static void test_repeat_announcement_is_heartbeat_not_duplicate(void) {
    AnnouncementPacket a = make_announce(MAC_LIGHT, DeviceRole::LIGHT, "L");
    DeviceRegistry::instance().processAnnouncement((uint8_t*)&a, sizeof(a));
    test_time_advance_us(1000000);
    DeviceRegistry::instance().processAnnouncement((uint8_t*)&a, sizeof(a));

    TEST_ASSERT_EQUAL_UINT8(1, DeviceRegistry::instance().getTotalCount());
    const DeviceEntry* d = DeviceRegistry::instance().findByMAC(MAC_LIGHT);
    TEST_ASSERT_EQUAL_UINT32(2, d->heartbeat_count);
}

static void test_own_announcement_ignored(void) {
    AnnouncementPacket a = make_announce(SELF, DeviceRole::CONTROLLER, "Me");
    DeviceRegistry::instance().processAnnouncement((uint8_t*)&a, sizeof(a));
    TEST_ASSERT_EQUAL_UINT8(0, DeviceRegistry::instance().getTotalCount());
}

static void test_bad_magic_rejected(void) {
    AnnouncementPacket a = make_announce(MAC_LIGHT, DeviceRole::LIGHT, "L");
    a.magic = 0x12345678;
    esp_err_t err = DeviceRegistry::instance().processAnnouncement((uint8_t*)&a, sizeof(a));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, err);
}

static void test_short_packet_rejected(void) {
    uint8_t junk[8] = {};
    esp_err_t err = DeviceRegistry::instance().processAnnouncement(junk, sizeof(junk));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_SIZE, err);
}

static void test_stale_device_marked_offline(void) {
    AnnouncementPacket a = make_announce(MAC_LIGHT, DeviceRole::LIGHT, "L");
    DeviceRegistry::instance().processAnnouncement((uint8_t*)&a, sizeof(a));
    TEST_ASSERT_EQUAL_UINT8(1, DeviceRegistry::instance().getOnlineCount());

    /* 31 s of silence → past the 30 s offline threshold */
    test_time_advance_us(31LL * 1000 * 1000);
    DeviceRegistry::instance().update();

    TEST_ASSERT_EQUAL_UINT8(0, DeviceRegistry::instance().getOnlineCount());
    const DeviceEntry* d = DeviceRegistry::instance().findByMAC(MAC_LIGHT);
    TEST_ASSERT_NOT_NULL(d);              /* still in table … */
    TEST_ASSERT_FALSE(d->online);         /* … but offline    */
    /* JOINED then LEFT */
    TEST_ASSERT_TRUE(g_events.back() == RegistryEvent::DEVICE_LEFT);
}

static void test_device_comes_back_online(void) {
    AnnouncementPacket a = make_announce(MAC_LIGHT, DeviceRole::LIGHT, "L");
    DeviceRegistry::instance().processAnnouncement((uint8_t*)&a, sizeof(a));
    test_time_advance_us(31LL * 1000 * 1000);
    DeviceRegistry::instance().update();
    TEST_ASSERT_EQUAL_UINT8(0, DeviceRegistry::instance().getOnlineCount());

    DeviceRegistry::instance().processAnnouncement((uint8_t*)&a, sizeof(a));
    TEST_ASSERT_EQUAL_UINT8(1, DeviceRegistry::instance().getOnlineCount());
}

static void test_get_devices_lists_all(void) {
    AnnouncementPacket a = make_announce(MAC_LIGHT, DeviceRole::LIGHT, "A");
    AnnouncementPacket b = make_announce(MAC_SENSOR, DeviceRole::SENSOR, "B");
    DeviceRegistry::instance().processAnnouncement((uint8_t*)&a, sizeof(a));
    DeviceRegistry::instance().processAnnouncement((uint8_t*)&b, sizeof(b));

    const DeviceEntry* out[MAX_DEVICES];
    uint8_t n = DeviceRegistry::instance().getDevices(out, MAX_DEVICES);
    TEST_ASSERT_EQUAL_UINT8(2, n);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_announcement_packet_is_32_bytes);
    RUN_TEST(test_new_device_joins);
    RUN_TEST(test_find_by_role_and_name);
    RUN_TEST(test_repeat_announcement_is_heartbeat_not_duplicate);
    RUN_TEST(test_own_announcement_ignored);
    RUN_TEST(test_bad_magic_rejected);
    RUN_TEST(test_short_packet_rejected);
    RUN_TEST(test_stale_device_marked_offline);
    RUN_TEST(test_device_comes_back_online);
    RUN_TEST(test_get_devices_lists_all);
    return UNITY_END();
}
