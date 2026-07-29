/**
 * Host-side Unity tests for mode-aware rules and scheduled tasks.
 *
 * The interesting behaviour is all at the boundary with room modes:
 *
 *   - A motion rule must not blind someone at 3 a.m., but a safety rule must
 *     never be silenced by a mode change.
 *   - A wake-up alarm must beat Sleep mode, and must then be undoable — the
 *     room has to remember what it was supposed to be.
 *   - A rule blocked by a mode must stay armed, not be consumed.
 */
#include <cstdio>
#include <cstring>

#include "unity.h"

#include "automation.h"
#include "config_store.h"
#include "device_directory.h"
#include "device_identity.h"
#include "esp_timer.h"
#include "protocol.h"
#include "room_directory.h"
#include "room_modes.h"

extern "C" void test_time_set_us(int64_t us);
extern "C" void test_time_advance_us(int64_t us);

static DeviceDirectory& dir() {
    return DeviceDirectory::instance();
}
static RoomDirectory& rooms() {
    return RoomDirectory::instance();
}
static ModeEngine& modes() {
    return ModeEngine::instance();
}
static AutomationEngine& automation() {
    return AutomationEngine::instance();
}

static constexpr uint16_t SENSOR_UID = 0x0200;
static constexpr uint16_t LIGHT_UID  = 0x0201;
static constexpr uint16_t LOCK_UID   = 0x0202;

/* ─── Capture transport ──────────────────────────────────────────────────── */

static MessagePacket g_cmds[64];
static int g_cmd_count;

static void resetCapture() {
    g_cmd_count = 0;
    std::memset(g_cmds, 0, sizeof(g_cmds));
}

static esp_err_t capture(const uint8_t* d, size_t l) {
    PacketType t;
    if (protoInspect(d, l, &t) != ProtoParse::OK || t != PacketType::MESSAGE) {
        return ESP_OK;
    }
    MessagePacket m;
    std::memcpy(&m, d, sizeof(m));
    if (g_cmd_count < 64) {
        g_cmds[g_cmd_count++] = m;
    }
    if (m.dst_uid != UID_BROADCAST) {
        AckPacket a;
        protoBuildAck(a, m.dst_uid, m.src_uid, m.seq_id, AckStatus::OK);
        Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&a), sizeof(a),
                                    Transport::ESPNOW, nullptr);
    }
    return ESP_OK;
}

static const MessagePacket* cmdFor(uint16_t uid) {
    for (int i = 0; i < g_cmd_count; i++) {
        if (g_cmds[i].dst_uid == uid) {
            return &g_cmds[i];
        }
    }
    return nullptr;
}

/** Publish a sensor reading into the state cache the rules read from. */
static void reportSensor(float temp, float humidity, bool motion, uint8_t light) {
    uint8_t st[10];
    protoPutF32(st + 0, temp);
    protoPutF32(st + 4, humidity);
    st[8] = motion ? 1 : 0;
    st[9] = light;
    modes().observeState(SENSOR_UID, DeviceType::SENSOR, st, 10);
}

/** A "turn the light on at 80%" action. */
static AutoAction lightOn(uint8_t level = 80) {
    AutoAction a;
    a.uid           = LIGHT_UID;
    a.device_type   = static_cast<uint8_t>(DeviceType::LIGHT);
    a.function_code = static_cast<uint8_t>(FnLight::SET_BRIGHTNESS);
    a.params[0]     = level;
    a.param_len     = 1;
    return a;
}

static uint16_t g_room;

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
    p.registerTransport(Transport::ESPNOW, capture,
                        [](const uint8_t*, const uint8_t* d, size_t l) { return capture(d, l); });
    p.setPeerLookup([](uint16_t uid, PeerRoute& out) { return dir().route(uid, out); });
}

void setUp(void) {
    test_time_set_us(1000000);
    bootOnce();
    test_config_reset();
    ConfigStore::instance().begin();
    dir().begin();
    rooms().begin();
    modes().begin();
    dir().clear();
    rooms().clear();
    automation().begin();

    g_room = rooms().create("Hall");
    dir().add(SENSOR_UID, DeviceType::SENSOR, "Hall Sensor", g_room);
    dir().add(LIGHT_UID, DeviceType::LIGHT, "Hall Light", g_room);
    dir().add(LOCK_UID, DeviceType::LOCK, "Front Door", g_room);
    dir().peerSeen(SENSOR_UID, Transport::ESPNOW, nullptr);
    dir().peerSeen(LIGHT_UID, Transport::ESPNOW, nullptr);
    dir().peerSeen(LOCK_UID, Transport::ESPNOW, nullptr);

    resetCapture();
}

void tearDown(void) {}

/* ─── Conditions ─────────────────────────────────────────────────────────── */

static uint16_t addMotionRule(bool mode_specific, uint16_t allowed_mode = 0) {
    SceneRule r;
    std::snprintf(r.name, sizeof(r.name), "Motion light");
    r.conditions[0].uid  = SENSOR_UID;
    r.conditions[0].type = static_cast<uint8_t>(CondType::MOTION);
    r.condition_count    = 1;
    r.actions[0]         = lightOn();
    r.action_count       = 1;
    r.room_uid           = g_room;
    r.mode_specific      = mode_specific;
    if (mode_specific) {
        r.allowed_modes[0]   = allowed_mode;
        r.allowed_mode_count = 1;
    }
    return automation().addRule(r);
}

static void test_rule_fires_when_conditions_hold(void) {
    addMotionRule(false);
    reportSensor(20.0f, 50.0f, /*motion=*/true, 30);

    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
    const MessagePacket* c = cmdFor(LIGHT_UID);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), c->function_code);
    TEST_ASSERT_EQUAL_UINT8(80, c->params[0]);
}

static void test_rule_does_not_fire_without_conditions(void) {
    addMotionRule(false);
    reportSensor(20.0f, 50.0f, /*motion=*/false, 30);
    TEST_ASSERT_EQUAL_UINT8(0, automation().evaluateRules());
    TEST_ASSERT_EQUAL_INT(0, g_cmd_count);
}

static void test_unknown_state_is_false_not_true(void) {
    /*
     * A device that has never reported must make its conditions false. A
     * motion rule that fires because it has no idea whether there is motion
     * would turn lights on at random.
     */
    addMotionRule(false);
    TEST_ASSERT_EQUAL_UINT8(0, automation().evaluateRules());
}

static void test_threshold_conditions(void) {
    SceneRule r;
    std::snprintf(r.name, sizeof(r.name), "Too warm");
    r.conditions[0].uid  = SENSOR_UID;
    r.conditions[0].type = static_cast<uint8_t>(CondType::TEMP_ABOVE);
    protoPutF32(r.conditions[0].threshold, 25.0f);
    r.condition_count = 1;
    r.actions[0]      = lightOn(10);
    r.action_count    = 1;
    r.one_shot        = false;
    automation().addRule(r);

    reportSensor(24.9f, 50.0f, false, 0);
    TEST_ASSERT_EQUAL_UINT8(0, automation().evaluateRules());

    reportSensor(25.1f, 50.0f, false, 0);
    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
}

static void test_all_conditions_must_hold(void) {
    SceneRule r;
    std::snprintf(r.name, sizeof(r.name), "Dark and moving");
    r.conditions[0].uid   = SENSOR_UID;
    r.conditions[0].type  = static_cast<uint8_t>(CondType::MOTION);
    r.conditions[1].uid   = SENSOR_UID;
    r.conditions[1].type  = static_cast<uint8_t>(CondType::LIGHT_BELOW);
    r.conditions[1].value = 20;
    r.condition_count     = 2;
    r.actions[0]          = lightOn();
    r.action_count        = 1;
    automation().addRule(r);

    /* Motion but bright: no. */
    reportSensor(20.0f, 50.0f, true, 80);
    TEST_ASSERT_EQUAL_UINT8(0, automation().evaluateRules());

    /* Motion and dark: yes. */
    reportSensor(20.0f, 50.0f, true, 5);
    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
}

static void test_offline_condition_uses_the_directory(void) {
    SceneRule r;
    std::snprintf(r.name, sizeof(r.name), "Sensor lost");
    r.conditions[0].uid  = SENSOR_UID;
    r.conditions[0].type = static_cast<uint8_t>(CondType::DEVICE_OFFLINE);
    r.condition_count    = 1;
    r.actions[0]         = lightOn();
    r.action_count       = 1;
    automation().addRule(r);

    TEST_ASSERT_EQUAL_UINT8(0, automation().evaluateRules());

    test_time_advance_us(static_cast<int64_t>(DEVICE_OFFLINE_MS) * 1000 + 1000);
    dir().sweepStale();
    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
}

static void test_one_shot_latches_and_rearms(void) {
    addMotionRule(false);
    reportSensor(20.0f, 50.0f, true, 30);

    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
    TEST_ASSERT_EQUAL_UINT8(0, automation().evaluateRules()); /* latched */

    /* Conditions clear, so it re-arms. */
    reportSensor(20.0f, 50.0f, false, 30);
    automation().evaluateRules();
    reportSensor(20.0f, 50.0f, true, 30);
    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
}

static void test_repeating_rule_fires_every_time(void) {
    SceneRule r;
    std::snprintf(r.name, sizeof(r.name), "Repeating");
    r.conditions[0].uid  = SENSOR_UID;
    r.conditions[0].type = static_cast<uint8_t>(CondType::MOTION);
    r.condition_count    = 1;
    r.actions[0]         = lightOn();
    r.action_count       = 1;
    r.one_shot           = false;
    automation().addRule(r);

    reportSensor(20.0f, 50.0f, true, 30);
    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
}

static void test_disabled_rule_does_not_fire(void) {
    const uint16_t id = addMotionRule(false);
    automation().enableRule(id, false);
    reportSensor(20.0f, 50.0f, true, 30);
    TEST_ASSERT_EQUAL_UINT8(0, automation().evaluateRules());
}

static void test_offline_targets_are_skipped_not_blocked(void) {
    SceneRule r;
    std::snprintf(r.name, sizeof(r.name), "Two lights");
    r.conditions[0].uid  = SENSOR_UID;
    r.conditions[0].type = static_cast<uint8_t>(CondType::MOTION);
    r.condition_count    = 1;
    r.actions[0]         = lightOn();
    r.actions[1]         = lightOn();
    r.actions[1].uid     = LOCK_UID;
    r.action_count       = 2;
    automation().addRule(r);

    reportSensor(20.0f, 50.0f, true, 30);
    /* Take the lock offline. The other action must still land. */
    test_time_advance_us(static_cast<int64_t>(DEVICE_OFFLINE_MS) * 1000 + 1000);
    dir().peerSeen(SENSOR_UID, Transport::ESPNOW, nullptr);
    dir().peerSeen(LIGHT_UID, Transport::ESPNOW, nullptr);
    dir().sweepStale();
    resetCapture();

    automation().evaluateRules();
    TEST_ASSERT_NOT_NULL(cmdFor(LIGHT_UID));
    TEST_ASSERT_NULL(cmdFor(LOCK_UID));
}

/* ─── Mode gating ────────────────────────────────────────────────────────── */

/** Put the room into a mode with the light off. @return the mode id. */
static uint16_t applyAMode() {
    const uint8_t off[6] = {0, 0, 0, 0, 0, 0};
    modes().observeState(LIGHT_UID, DeviceType::LIGHT, off, 6);
    uint16_t id = 0;
    modes().recordMode(g_room, 0, "Sleep", &id);
    modes().applyMode(g_room, id);
    resetCapture();
    return id;
}

static void test_non_specific_rule_runs_in_every_mode(void) {
    /*
     * The safety case. "If smoke, unlock the doors" must not be silenced
     * because someone put the house in Sleep.
     */
    applyAMode();
    addMotionRule(/*mode_specific=*/false);
    reportSensor(20.0f, 50.0f, true, 30);
    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
}

static void test_mode_specific_rule_is_dormant_in_the_wrong_mode(void) {
    /* The 3 a.m. case: a motion rule must not blind someone in Sleep. */
    const uint16_t sleep_id = applyAMode();
    addMotionRule(/*mode_specific=*/true, sleep_id + 100); /* some other mode */
    reportSensor(20.0f, 50.0f, true, 30);

    TEST_ASSERT_EQUAL_UINT8(0, automation().evaluateRules());
    TEST_ASSERT_EQUAL_INT(0, g_cmd_count);
    TEST_ASSERT_EQUAL_UINT32(1, automation().stats().rules_suppressed);
}

static void test_mode_specific_rule_fires_in_its_own_mode(void) {
    const uint16_t sleep_id = applyAMode();
    addMotionRule(/*mode_specific=*/true, sleep_id);
    reportSensor(20.0f, 50.0f, true, 30);
    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
}

static void test_a_suppressed_rule_stays_armed(void) {
    /*
     * Dormant, not consumed. The rule must fire the moment the room returns
     * to a mode it is allowed in — otherwise a one-shot rule blocked once
     * would be silently lost.
     */
    const uint16_t sleep_id = applyAMode();
    uint16_t other          = 0;
    modes().recordMode(g_room, 0, "Day", &other);

    addMotionRule(/*mode_specific=*/true, other);
    reportSensor(20.0f, 50.0f, true, 30);
    TEST_ASSERT_EQUAL_UINT8(0, automation().evaluateRules());

    /* Switch to the allowed mode. Conditions still hold. */
    modes().applyMode(g_room, other);
    resetCapture();
    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
    (void)sleep_id;
}

static void test_mode_specific_rule_with_no_mode_applied_is_dormant(void) {
    /* "Only in these modes" cannot include "no mode at all". */
    addMotionRule(/*mode_specific=*/true, MODE_ID_SLEEP);
    reportSensor(20.0f, 50.0f, true, 30);
    TEST_ASSERT_EQUAL_UINT8(0, automation().evaluateRules());
}

static void test_mode_specific_but_roomless_rule_still_runs(void) {
    /* Nothing to compare against; making it permanently dormant would be a
     * silent failure rather than a decision. */
    SceneRule r;
    std::snprintf(r.name, sizeof(r.name), "Global");
    r.conditions[0].uid  = SENSOR_UID;
    r.conditions[0].type = static_cast<uint8_t>(CondType::MOTION);
    r.condition_count    = 1;
    r.actions[0]         = lightOn();
    r.action_count       = 1;
    r.mode_specific      = true;
    r.room_uid           = UID_NONE;
    automation().addRule(r);

    reportSensor(20.0f, 50.0f, true, 30);
    TEST_ASSERT_EQUAL_UINT8(1, automation().evaluateRules());
}

/* ─── Scheduled tasks ────────────────────────────────────────────────────── */

static uint16_t addDailyTask(uint8_t hour, uint8_t minute, bool override_mode,
                             uint32_t override_ms = 0) {
    ScheduledTask t;
    std::snprintf(t.name, sizeof(t.name), "Wake up");
    t.type          = static_cast<uint8_t>(TaskType::DAILY);
    t.hour          = hour;
    t.minute        = minute;
    t.actions[0]    = lightOn(50);
    t.action_count  = 1;
    t.room_uid      = g_room;
    t.override_mode = override_mode;
    t.override_ms   = override_ms;
    return automation().addTask(t);
}

static void test_daily_task_needs_the_clock(void) {
    /* Firing "07:00 wake up" at an unknown time is worse than not firing. */
    addDailyTask(7, 0, true);
    TEST_ASSERT_FALSE(automation().isTimeSet());
    TEST_ASSERT_EQUAL_UINT8(0, automation().runDueTasks());
}

static void test_daily_task_runs_at_its_time_once(void) {
    addDailyTask(7, 0, true);
    automation().setTime(6, 59);
    TEST_ASSERT_EQUAL_UINT8(0, automation().runDueTasks());

    automation().setTime(7, 0);
    TEST_ASSERT_EQUAL_UINT8(1, automation().runDueTasks());
    const MessagePacket* c = cmdFor(LIGHT_UID);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_UINT8(50, c->params[0]);

    /* Same minute again must not re-run. */
    TEST_ASSERT_EQUAL_UINT8(0, automation().runDueTasks());
}

static void test_new_day_rearms(void) {
    addDailyTask(7, 0, true);
    automation().setTime(7, 0);
    automation().runDueTasks();
    automation().newDay();
    automation().setTime(7, 0);
    TEST_ASSERT_EQUAL_UINT8(1, automation().runDueTasks());
}

static void test_crossing_midnight_rearms_automatically(void) {
    addDailyTask(7, 0, true);
    automation().setTime(7, 0);
    automation().runDueTasks();

    /* The clock going backwards means a new day. */
    automation().setTime(23, 59);
    automation().setTime(0, 1);
    automation().setTime(7, 0);
    TEST_ASSERT_EQUAL_UINT8(1, automation().runDueTasks());
}

static void test_interval_task(void) {
    ScheduledTask t;
    std::snprintf(t.name, sizeof(t.name), "Every 10s");
    t.type         = static_cast<uint8_t>(TaskType::INTERVAL);
    t.interval_s   = 10;
    t.actions[0]   = lightOn(30);
    t.action_count = 1;
    automation().addTask(t);

    TEST_ASSERT_EQUAL_UINT8(0, automation().runDueTasks());
    test_time_advance_us(10 * 1000 * 1000 + 1000);
    TEST_ASSERT_EQUAL_UINT8(1, automation().runDueTasks());
    TEST_ASSERT_EQUAL_UINT8(0, automation().runDueTasks());
}

static void test_one_shot_task_disables_itself(void) {
    ScheduledTask t;
    std::snprintf(t.name, sizeof(t.name), "Once");
    t.type            = static_cast<uint8_t>(TaskType::ONE_SHOT);
    t.hour            = 9;
    t.minute          = 30;
    t.actions[0]      = lightOn();
    t.action_count    = 1;
    const uint16_t id = automation().addTask(t);

    automation().setTime(9, 30);
    TEST_ASSERT_EQUAL_UINT8(1, automation().runDueTasks());
    TEST_ASSERT_FALSE(automation().findTask(id)->enabled);
}

static void test_override_task_beats_the_mode_and_is_reversible(void) {
    /*
     * The wake-up alarm. Sleep mode says the light is off; the alarm must win,
     * and the room must remember what it was supposed to be so the override
     * can be undone.
     */
    applyAMode();
    addDailyTask(7, 0, /*override_mode=*/true);
    automation().setTime(7, 0);

    TEST_ASSERT_EQUAL_UINT8(1, automation().runDueTasks());
    TEST_ASSERT_NOT_NULL(cmdFor(LIGHT_UID));

    /* Registered as a drift, so the UI shows it and snap-back can undo it. */
    TEST_ASSERT_TRUE(modes().isOverridden(LIGHT_UID));
    TEST_ASSERT_EQUAL_UINT16(1, modes().overrideCount(g_room));
}

static void test_non_override_task_yields_to_the_mode(void) {
    /* "At dusk close the blinds" is sensible when someone is home and noise
     * when the house is in Outside. */
    applyAMode();
    addDailyTask(7, 0, /*override_mode=*/false);
    automation().setTime(7, 0);

    TEST_ASSERT_EQUAL_UINT8(0, automation().runDueTasks());
    TEST_ASSERT_EQUAL_INT(0, g_cmd_count);
    TEST_ASSERT_EQUAL_UINT32(1, automation().stats().tasks_skipped);
}

static void test_non_override_task_runs_when_no_mode_is_active(void) {
    addDailyTask(7, 0, /*override_mode=*/false);
    automation().setTime(7, 0);
    TEST_ASSERT_EQUAL_UINT8(1, automation().runDueTasks());
}

static void test_timed_override_expires_and_snaps_back(void) {
    /*
     * The whole point of override_ms: an alarm is temporary. After it lapses
     * the room returns to the mode it was in, without anyone intervening.
     */
    applyAMode();
    addDailyTask(7, 0, /*override_mode=*/true, /*override_ms=*/3600000);
    automation().setTime(7, 0);
    automation().runDueTasks();
    TEST_ASSERT_EQUAL_UINT16(1, modes().overrideCount(g_room));

    TEST_ASSERT_EQUAL_UINT8(0, automation().expireOverrides());

    test_time_advance_us(3600LL * 1000 * 1000 + 1000);
    resetCapture();
    TEST_ASSERT_EQUAL_UINT8(1, automation().expireOverrides());

    /* Snapped back: the light is commanded off again and the drift cleared. */
    const MessagePacket* c = cmdFor(LIGHT_UID);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLight::OFF), c->function_code);
    TEST_ASSERT_EQUAL_UINT16(0, modes().overrideCount(g_room));
}

static void test_untimed_override_does_not_expire(void) {
    /* override_ms == 0 means "until the mode is next applied", so nothing
     * should expire it on a timer. */
    applyAMode();
    addDailyTask(7, 0, true, /*override_ms=*/0);
    automation().setTime(7, 0);
    automation().runDueTasks();

    test_time_advance_us(24LL * 3600 * 1000 * 1000);
    TEST_ASSERT_EQUAL_UINT8(0, automation().expireOverrides());
    TEST_ASSERT_TRUE(modes().isOverridden(LIGHT_UID));
}

/* ─── Housekeeping ───────────────────────────────────────────────────────── */

static void test_add_remove_and_limits(void) {
    const uint16_t id = addMotionRule(false);
    TEST_ASSERT_TRUE(id != 0);
    TEST_ASSERT_EQUAL_UINT16(1, automation().ruleCount());
    TEST_ASSERT_NOT_NULL(automation().findRule(id));

    TEST_ASSERT_EQUAL_INT(ESP_OK, automation().removeRule(id));
    TEST_ASSERT_EQUAL_UINT16(0, automation().ruleCount());
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, automation().removeRule(id));
}

static void test_rule_table_full(void) {
    for (int i = 0; i < MAX_RULES; i++) {
        TEST_ASSERT_TRUE(addMotionRule(false) != 0);
    }
    TEST_ASSERT_EQUAL_UINT16(0, addMotionRule(false));
}

static void test_impossible_time_is_ignored(void) {
    automation().setTime(7, 0);
    automation().setTime(25, 0);
    automation().setTime(7, 61);
    /* Still the last valid value. */
    addDailyTask(7, 0, true);
    TEST_ASSERT_EQUAL_UINT8(1, automation().runDueTasks());
}

/* ─── Runner ─────────────────────────────────────────────────────────────── */

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_rule_fires_when_conditions_hold);
    RUN_TEST(test_rule_does_not_fire_without_conditions);
    RUN_TEST(test_unknown_state_is_false_not_true);
    RUN_TEST(test_threshold_conditions);
    RUN_TEST(test_all_conditions_must_hold);
    RUN_TEST(test_offline_condition_uses_the_directory);
    RUN_TEST(test_one_shot_latches_and_rearms);
    RUN_TEST(test_repeating_rule_fires_every_time);
    RUN_TEST(test_disabled_rule_does_not_fire);
    RUN_TEST(test_offline_targets_are_skipped_not_blocked);

    RUN_TEST(test_non_specific_rule_runs_in_every_mode);
    RUN_TEST(test_mode_specific_rule_is_dormant_in_the_wrong_mode);
    RUN_TEST(test_mode_specific_rule_fires_in_its_own_mode);
    RUN_TEST(test_a_suppressed_rule_stays_armed);
    RUN_TEST(test_mode_specific_rule_with_no_mode_applied_is_dormant);
    RUN_TEST(test_mode_specific_but_roomless_rule_still_runs);

    RUN_TEST(test_daily_task_needs_the_clock);
    RUN_TEST(test_daily_task_runs_at_its_time_once);
    RUN_TEST(test_new_day_rearms);
    RUN_TEST(test_crossing_midnight_rearms_automatically);
    RUN_TEST(test_interval_task);
    RUN_TEST(test_one_shot_task_disables_itself);
    RUN_TEST(test_override_task_beats_the_mode_and_is_reversible);
    RUN_TEST(test_non_override_task_yields_to_the_mode);
    RUN_TEST(test_non_override_task_runs_when_no_mode_is_active);
    RUN_TEST(test_timed_override_expires_and_snaps_back);
    RUN_TEST(test_untimed_override_does_not_expire);

    RUN_TEST(test_add_remove_and_limits);
    RUN_TEST(test_rule_table_full);
    RUN_TEST(test_impossible_time_is_ignored);

    return UNITY_END();
}
