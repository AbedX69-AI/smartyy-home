/**
 * Host-side Unity tests for SceneEngine (rules, one-shot firing, actions).
 *
 * Actions resolve targets through DeviceRegistry and send through
 * MessageProtocol — both real; only the transport + clock are fakes.
 */
#include <cstring>
#include <vector>
#include "unity.h"
#include "scene_engine.h"
#include "device_registry.h"
#include "message_protocol.h"
#include "esp_timer.h"

static const uint8_t MAC_LIGHT[6] = {0x22, 0x22, 0x22, 0x22, 0x22, 0x01};

/* Capture what the protocol sends. */
struct SentCmd { uint8_t dst[6]; uint8_t cmd; uint8_t payload0; };
static std::vector<SentCmd> g_sent;

static void announce_light(bool online_now = true) {
    AnnouncementPacket p{};
    p.magic = 0x534D4854;
    memcpy(p.mac, MAC_LIGHT, 6);
    p.role = (uint8_t)DeviceRole::LIGHT;
    p.transports = TRANSPORT_ESPNOW;
    p.state_flags = STATE_FLAG_ONLINE;
    strncpy(p.name, "Scene Light", DEVICE_NAME_LEN - 1);
    DeviceRegistry::instance().processAnnouncement((uint8_t*)&p, sizeof(p));
    (void)online_now;
}

void setUp(void) {
    g_sent.clear();
    test_time_set_us(1000000);

    DeviceRegistry& reg = DeviceRegistry::instance();
    reg.clearDevices();
    DeviceIdentity me;
    me.role = DeviceRole::CONTROLLER;
    me.setName("Ctl");
    reg.setSelf(me);
    reg.begin(5000, 30000);

    MessageProtocol& mp = MessageProtocol::instance();
    mp.begin();
    mp.registerTransport(TRANSPORT_ESPNOW,
        [](const uint8_t* data, uint8_t len) -> esp_err_t {
            const MessagePacket* p = (const MessagePacket*)data;
            SentCmd s{}; memcpy(s.dst, p->dst_mac, 6);
            s.cmd = p->cmd_id; s.payload0 = p->payload[0];
            if (len >= sizeof(MessagePacket)) g_sent.push_back(s);
            return ESP_OK;
        },
        [](const uint8_t dst[6], const uint8_t* data, uint8_t len) -> esp_err_t {
            const MessagePacket* p = (const MessagePacket*)data;
            SentCmd s{}; memcpy(s.dst, dst, 6);
            s.cmd = p->cmd_id; s.payload0 = p->payload[0];
            if (len >= sizeof(MessagePacket)) g_sent.push_back(s);
            return ESP_OK;
        });

    SceneEngine::instance().clearRules();
    announce_light();
    g_sent.clear();   /* drop anything setup produced */
}

void tearDown(void) {
    DeviceRegistry::instance().stop();
}

static void test_add_and_count_rules(void) {
    SceneEngine& se = SceneEngine::instance();
    TEST_ASSERT_EQUAL_UINT8(0, se.getRuleCount());
    int idx = se.addRule(Condition::tempAbove(30.0f),
                         Action::cmdOff(DeviceRole::LIGHT), "Hot off");
    TEST_ASSERT_TRUE(idx >= 0);
    TEST_ASSERT_EQUAL_UINT8(1, se.getRuleCount());
    TEST_ASSERT_NOT_NULL(se.getRule(idx));
    TEST_ASSERT_EQUAL_STRING("Hot off", se.getRule(idx)->name);
}

static void test_rule_fires_when_condition_met(void) {
    SceneEngine& se = SceneEngine::instance();
    se.addRule(Condition::tempAbove(30.0f), Action::cmdOff(DeviceRole::LIGHT), "Hot off");

    se.evaluate(25.0f, 50.0f, true);       /* below threshold: nothing */
    TEST_ASSERT_EQUAL_INT(0, (int)g_sent.size());

    se.evaluate(35.0f, 50.0f, true);       /* above: fires OFF at the light */
    TEST_ASSERT_EQUAL_INT(1, (int)g_sent.size());
    TEST_ASSERT_EQUAL_UINT8((uint8_t)CmdId::OFF, g_sent[0].cmd);
    TEST_ASSERT_EQUAL_MEMORY(MAC_LIGHT, g_sent[0].dst, 6);
}

static void test_one_shot_rule_fires_once_until_reset(void) {
    SceneEngine& se = SceneEngine::instance();
    se.addRule(Condition::tempAbove(30.0f), Action::cmdOff(DeviceRole::LIGHT), "Once", true);

    se.evaluate(35.0f, 50.0f, true);
    se.evaluate(36.0f, 50.0f, true);       /* still hot → must NOT refire */
    TEST_ASSERT_EQUAL_INT(1, (int)g_sent.size());

    se.evaluate(20.0f, 50.0f, true);       /* condition resets */
    se.evaluate(40.0f, 50.0f, true);       /* fires again */
    TEST_ASSERT_EQUAL_INT(2, (int)g_sent.size());
}

static void test_repeating_rule_fires_every_evaluate(void) {
    SceneEngine& se = SceneEngine::instance();
    se.addRule(Condition::humAbove(60.0f), Action::cmdOn(DeviceRole::LIGHT), "Rep", false);

    se.evaluate(20.0f, 70.0f, false);
    se.evaluate(20.0f, 75.0f, false);
    TEST_ASSERT_EQUAL_INT(2, (int)g_sent.size());
}

static void test_level_action_carries_value(void) {
    SceneEngine& se = SceneEngine::instance();
    se.addRule(Condition::tempBelow(10.0f),
               Action::cmdLevel(DeviceRole::LIGHT, 200), "Dim");
    se.evaluate(5.0f, 50.0f, false);
    TEST_ASSERT_EQUAL_INT(1, (int)g_sent.size());
    TEST_ASSERT_EQUAL_UINT8((uint8_t)CmdId::SET_LEVEL, g_sent[0].cmd);
    TEST_ASSERT_EQUAL_UINT8(200, g_sent[0].payload0);
}

static void test_action_skipped_when_target_offline(void) {
    SceneEngine& se = SceneEngine::instance();
    se.addRule(Condition::tempAbove(30.0f), Action::cmdOff(DeviceRole::LIGHT), "Off");

    /* age the light out */
    test_time_advance_us(31LL * 1000 * 1000);
    DeviceRegistry::instance().update();

    se.evaluate(35.0f, 50.0f, true);
    TEST_ASSERT_EQUAL_INT(0, (int)g_sent.size());
}

static void test_trigger_scene_manually(void) {
    SceneEngine& se = SceneEngine::instance();
    int idx = se.addRule(Condition::tempAbove(99.0f),   /* never auto-fires */
                         Action::cmdToggle(DeviceRole::LIGHT), "Preset");
    se.triggerScene((uint8_t)idx);
    TEST_ASSERT_EQUAL_INT(1, (int)g_sent.size());
    TEST_ASSERT_EQUAL_UINT8((uint8_t)CmdId::TOGGLE, g_sent[0].cmd);
}

static void test_trigger_unconfigured_scene_is_safe(void) {
    SceneEngine::instance().triggerScene(12);   /* nothing there */
    SceneEngine::instance().triggerScene(255);  /* out of range  */
    TEST_ASSERT_EQUAL_INT(0, (int)g_sent.size());
}

static void test_remove_and_clear_rules(void) {
    SceneEngine& se = SceneEngine::instance();
    int idx = se.addRule(Condition::tempAbove(30.0f), Action::cmdOff(DeviceRole::LIGHT), "R");
    se.removeRule(idx);
    TEST_ASSERT_EQUAL_UINT8(0, se.getRuleCount());
    se.evaluate(35.0f, 50.0f, true);
    TEST_ASSERT_EQUAL_INT(0, (int)g_sent.size());
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_add_and_count_rules);
    RUN_TEST(test_rule_fires_when_condition_met);
    RUN_TEST(test_one_shot_rule_fires_once_until_reset);
    RUN_TEST(test_repeating_rule_fires_every_evaluate);
    RUN_TEST(test_level_action_carries_value);
    RUN_TEST(test_action_skipped_when_target_offline);
    RUN_TEST(test_trigger_scene_manually);
    RUN_TEST(test_trigger_unconfigured_scene_is_safe);
    RUN_TEST(test_remove_and_clear_rules);
    return UNITY_END();
}
