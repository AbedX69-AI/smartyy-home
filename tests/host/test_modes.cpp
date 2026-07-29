/**
 * Host-side Unity tests for room modes, overrides and snap-back.
 *
 * Two areas carry most of the risk:
 *
 *   modeStateToCommand()  the only per-device-type knowledge in the system.
 *                         Getting a light wrong here means "Sleep" turns the
 *                         lights ON at 10%, or leaves them off entirely.
 *
 *   override bookkeeping  a device manually returned to its mode target must
 *                         stop counting as drifted, or the UI's "3 devices
 *                         differ from Sleep" is permanently wrong.
 */
#include <cstdio>
#include <cstring>

#include "unity.h"

#include "config_store.h"
#include "device_directory.h"
#include "device_identity.h"
#include "esp_timer.h"
#include "protocol.h"
#include "room_modes.h"
#include "room_directory.h"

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

/* ─── Capture transport ──────────────────────────────────────────────────── */

static MessagePacket g_cmds[64];
static int g_cmd_count;
/** Devices the fake network will refuse to ACK, to simulate a dead node. */
static uint16_t g_silent_uid;

static void resetCapture() {
    g_cmd_count  = 0;
    g_silent_uid = UID_BROADCAST;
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
    /* ACK straight back so Protocol::send() completes, unless the test has
     * declared this device silent. */
    if (m.dst_uid != UID_BROADCAST && m.dst_uid != g_silent_uid) {
        AckPacket a;
        protoBuildAck(a, m.dst_uid, m.src_uid, m.seq_id, AckStatus::OK);
        Protocol::instance().ingest(reinterpret_cast<const uint8_t*>(&a), sizeof(a),
                                    Transport::ESPNOW, nullptr);
    }
    return ESP_OK;
}

/** @return The command sent to @p uid, or nullptr. */
static const MessagePacket* cmdFor(uint16_t uid) {
    for (int i = 0; i < g_cmd_count; i++) {
        if (g_cmds[i].dst_uid == uid) {
            return &g_cmds[i];
        }
    }
    return nullptr;
}

/** Register a device, mark it online, and cache a status for it. */
static void addDevice(uint16_t uid, DeviceType type, uint16_t room, const uint8_t* status,
                      uint8_t len) {
    dir().add(uid, type, "d", room);
    dir().peerSeen(uid, Transport::ESPNOW, nullptr);
    if (status != nullptr) {
        modes().observeState(uid, type, status, len);
    }
}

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
    resetCapture();
}

void tearDown(void) {}

/* ═══════════════════════════════════════════════════════════════════════════
 * State -> command translation
 * ═══════════════════════════════════════════════════════════════════════════ */

static void test_light_off_records_off_not_dim(void) {
    /*
     * The bug this prevents: a light reporting [off, 80, ...] naively becomes
     * "set brightness 80", and applying the mode turns a light ON that the
     * user had deliberately switched off.
     */
    const uint8_t off[6] = {0, 80, 255, 128, 0, 50};
    ModeDeviceState s;
    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::LIGHT, off, 6, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLight::OFF), s.function_code);
    TEST_ASSERT_EQUAL_UINT8(0, s.param_len);
}

static void test_light_on_records_level_and_colour(void) {
    const uint8_t on[6] = {1, 80, 255, 128, 0, 50};
    ModeDeviceState s;
    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::LIGHT, on, 6, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLight::SET_LEVEL_RGB), s.function_code);
    TEST_ASSERT_EQUAL_UINT8(4, s.param_len);
    TEST_ASSERT_EQUAL_UINT8(80, s.params[0]);
    TEST_ASSERT_EQUAL_UINT8(255, s.params[1]);
    TEST_ASSERT_EQUAL_UINT8(128, s.params[2]);
    TEST_ASSERT_EQUAL_UINT8(0, s.params[3]);
}

static void test_light_without_colour_falls_back_to_brightness(void) {
    const uint8_t on[2] = {1, 42};
    ModeDeviceState s;
    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::LIGHT, on, 2, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), s.function_code);
    TEST_ASSERT_EQUAL_UINT8(42, s.params[0]);
}

static void test_binary_types(void) {
    ModeDeviceState s;
    const uint8_t on[1]  = {1};
    const uint8_t off[1] = {0};

    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::SWITCH, on, 1, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnSwitch::ON), s.function_code);
    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::OUTLET, off, 1, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnOutlet::OFF), s.function_code);
    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::LOCK, on, 1, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLock::LOCK), s.function_code);
}

static void test_blinds_capture_position(void) {
    const uint8_t pos[1] = {65};
    ModeDeviceState s;
    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::BLINDS, pos, 1, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnBlinds::SET_POSITION), s.function_code);
    TEST_ASSERT_EQUAL_UINT8(65, s.params[0]);
}

static void test_garage_snaps_to_open_or_closed(void) {
    /* "Half open" is not a state a door can be commanded into. */
    ModeDeviceState s;
    const uint8_t mostly_open[2] = {80, 0};
    const uint8_t mostly_shut[2] = {10, 0};
    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::GARAGE_DOOR, mostly_open, 2, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnGarage::OPEN), s.function_code);
    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::GARAGE_DOOR, mostly_shut, 2, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnGarage::CLOSE), s.function_code);
}

static void test_fan_speed(void) {
    ModeDeviceState s;
    const uint8_t running[2] = {1, 70};
    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::FAN, running, 2, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnFan::SET_SPEED), s.function_code);
    TEST_ASSERT_EQUAL_UINT8(70, s.params[0]);

    const uint8_t stopped[2] = {0, 70};
    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::FAN, stopped, 2, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnFan::OFF), s.function_code);
}

static void test_thermostat_captures_setpoint_as_float(void) {
    uint8_t st[9];
    protoPutF32(st + 0, 21.5f); /* setpoint */
    protoPutF32(st + 4, 19.0f); /* current reading - not a target */
    st[8] = static_cast<uint8_t>(ThermostatMode::HEAT);

    ModeDeviceState s;
    TEST_ASSERT_TRUE(modeStateToCommand(DeviceType::THERMOSTAT, st, 9, s));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnThermostat::SET_SETPOINT), s.function_code);
    TEST_ASSERT_EQUAL_UINT8(4, s.param_len);
    TEST_ASSERT_EQUAL_FLOAT(21.5f, protoGetF32(s.params));
}

static void test_sensors_are_not_controllable(void) {
    /* A sensor in a mode would store a target that can never be commanded. */
    TEST_ASSERT_FALSE(modeTypeIsControllable(DeviceType::SENSOR));
    TEST_ASSERT_TRUE(modeTypeIsControllable(DeviceType::LIGHT));

    ModeDeviceState s;
    const uint8_t reading[8] = {0};
    TEST_ASSERT_FALSE(modeStateToCommand(DeviceType::SENSOR, reading, 8, s));
}

static void test_short_status_is_refused(void) {
    ModeDeviceState s;
    const uint8_t tiny[1] = {1};
    TEST_ASSERT_FALSE(modeStateToCommand(DeviceType::LIGHT, tiny, 1, s));
    TEST_ASSERT_FALSE(modeStateToCommand(DeviceType::SWITCH, tiny, 0, s));
    TEST_ASSERT_FALSE(modeStateToCommand(DeviceType::LIGHT, nullptr, 6, s));
}

/* ═══════════════════════════════════════════════════════════════════════════
 * State cache
 * ═══════════════════════════════════════════════════════════════════════════ */

static void test_cache_records_and_ages(void) {
    const uint8_t st[2] = {1, 60};
    modes().observeState(0x0200, DeviceType::LIGHT, st, 2);

    const CachedState* c = modes().cachedState(0x0200);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_UINT8(60, c->data[1]);
    TEST_ASSERT_EQUAL_INT64(0, modes().stateAgeMs(0x0200));

    test_time_advance_us(5000 * 1000);
    TEST_ASSERT_EQUAL_INT64(5000, modes().stateAgeMs(0x0200));

    /* Never-seen device reports -1 rather than a misleading zero. */
    TEST_ASSERT_EQUAL_INT64(-1, modes().stateAgeMs(0x0999));
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Record and apply
 * ═══════════════════════════════════════════════════════════════════════════ */

static void test_record_then_apply_round_trip(void) {
    const uint16_t kitchen    = rooms().create("Kitchen");
    const uint8_t light_on[6] = {1, 80, 255, 128, 0, 50};
    const uint8_t sw_on[1]    = {1};
    addDevice(0x0200, DeviceType::LIGHT, kitchen, light_on, 6);
    addDevice(0x0201, DeviceType::SWITCH, kitchen, sw_on, 1);

    uint16_t id = 0;
    TEST_ASSERT_EQUAL_INT(ESP_OK, modes().recordMode(kitchen, 0, "Movie", &id));
    TEST_ASSERT_TRUE(id >= MODE_ID_CUSTOM_FIRST);

    RoomMode m;
    TEST_ASSERT_TRUE(modes().loadMode(kitchen, id, m));
    TEST_ASSERT_EQUAL_STRING("Movie", m.name);
    TEST_ASSERT_EQUAL_UINT8(2, m.state_count);

    resetCapture();
    uint8_t commanded = 0;
    TEST_ASSERT_EQUAL_INT(ESP_OK, modes().applyMode(kitchen, id, &commanded));
    TEST_ASSERT_EQUAL_UINT8(2, commanded);

    const MessagePacket* light_cmd = cmdFor(0x0200);
    TEST_ASSERT_NOT_NULL(light_cmd);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLight::SET_LEVEL_RGB), light_cmd->function_code);
    TEST_ASSERT_EQUAL_UINT8(80, light_cmd->params[0]);

    /* The room now knows which mode is active. */
    TEST_ASSERT_EQUAL_UINT16(id, rooms().find(kitchen)->current_mode);
}

static void test_record_skips_sensors_and_uncached_devices(void) {
    const uint16_t room       = rooms().create("Study");
    const uint8_t light_on[6] = {1, 50, 0, 0, 0, 0};
    addDevice(0x0200, DeviceType::LIGHT, room, light_on, 6);

    /* A sensor: nothing to set. */
    const uint8_t reading[8] = {0};
    addDevice(0x0201, DeviceType::SENSOR, room, reading, 8);

    /* A light that has never reported: recording an invented target would
     * command it into a state nobody chose. */
    addDevice(0x0202, DeviceType::LIGHT, room, nullptr, 0);

    uint16_t id = 0;
    TEST_ASSERT_EQUAL_INT(ESP_OK, modes().recordMode(room, 0, "Study", &id));

    RoomMode m;
    modes().loadMode(room, id, m);
    TEST_ASSERT_EQUAL_UINT8(1, m.state_count);
    TEST_ASSERT_EQUAL_UINT16(0x0200, m.states[0].uid);
}

static void test_apply_skips_offline_devices_without_blocking(void) {
    const uint16_t room = rooms().create("Hall");
    const uint8_t on[6] = {1, 50, 0, 0, 0, 0};
    addDevice(0x0200, DeviceType::LIGHT, room, on, 6);
    addDevice(0x0201, DeviceType::LIGHT, room, on, 6);

    uint16_t id = 0;
    modes().recordMode(room, 0, "Hall", &id);

    /* One device goes dark. Applying the mode must still do the rest — a mode
     * that gives up because one light is unplugged is useless. */
    test_time_advance_us(static_cast<int64_t>(DEVICE_OFFLINE_MS) * 1000 + 1000);
    dir().peerSeen(0x0200, Transport::ESPNOW, nullptr); /* 0x0200 alive */
    dir().sweepStale();                                 /* 0x0201 swept */
    TEST_ASSERT_FALSE(dir().find(0x0201)->isOnline());

    resetCapture();
    uint8_t commanded = 0;
    TEST_ASSERT_EQUAL_INT(ESP_OK, modes().applyMode(room, id, &commanded));
    TEST_ASSERT_EQUAL_UINT8(1, commanded);
    TEST_ASSERT_NOT_NULL(cmdFor(0x0200));
    TEST_ASSERT_NULL(cmdFor(0x0201));
}

static void test_apply_unknown_mode(void) {
    const uint16_t room = rooms().create("Empty");
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, modes().applyMode(room, 0x00FF));
}

static void test_record_needs_a_real_room(void) {
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, modes().recordMode(0x0999, 0, "X"));
}

static void test_modes_persist_and_are_deletable(void) {
    const uint16_t room = rooms().create("Den");
    const uint8_t on[6] = {1, 33, 0, 0, 0, 0};
    addDevice(0x0200, DeviceType::LIGHT, room, on, 6);

    uint16_t id = 0;
    modes().recordMode(room, 0, "Den Mode", &id);
    TEST_ASSERT_TRUE(modes().hasMode(room, id));

    RoomMode m;
    TEST_ASSERT_TRUE(modes().loadMode(room, id, m));
    TEST_ASSERT_EQUAL_UINT8(33, m.states[0].params[0]);

    TEST_ASSERT_EQUAL_INT(ESP_OK, modes().deleteMode(room, id));
    TEST_ASSERT_FALSE(modes().hasMode(room, id));
}

static void test_two_rooms_keep_separate_modes(void) {
    const uint16_t a     = rooms().create("A");
    const uint16_t b     = rooms().create("B");
    const uint8_t on[6]  = {1, 10, 0, 0, 0, 0};
    const uint8_t on2[6] = {1, 90, 0, 0, 0, 0};
    addDevice(0x0200, DeviceType::LIGHT, a, on, 6);
    addDevice(0x0201, DeviceType::LIGHT, b, on2, 6);

    uint16_t ida = 0, idb = 0;
    modes().recordMode(a, 0, "A mode", &ida);
    modes().recordMode(b, 0, "B mode", &idb);

    RoomMode ma, mb;
    modes().loadMode(a, ida, ma);
    modes().loadMode(b, idb, mb);
    TEST_ASSERT_EQUAL_UINT8(10, ma.states[0].params[0]);
    TEST_ASSERT_EQUAL_UINT8(90, mb.states[0].params[0]);
}

/* ─── Built-ins ──────────────────────────────────────────────────────────── */

static void test_seed_builtins(void) {
    const uint16_t room = rooms().create("Bedroom");
    const uint8_t on[6] = {1, 70, 0, 0, 0, 0};
    addDevice(0x0200, DeviceType::LIGHT, room, on, 6);
    addDevice(0x0201, DeviceType::LOCK, room, on, 1);

    TEST_ASSERT_EQUAL_INT(ESP_OK, modes().seedBuiltIns(room));
    TEST_ASSERT_TRUE(modes().hasMode(room, MODE_ID_OUTSIDE));
    TEST_ASSERT_TRUE(modes().hasMode(room, MODE_ID_SLEEP));
    TEST_ASSERT_TRUE(modes().hasMode(room, MODE_ID_HOME));

    /* Outside is off and locked regardless of what the room looked like. */
    RoomMode outside;
    modes().loadMode(room, MODE_ID_OUTSIDE, outside);
    for (uint8_t i = 0; i < outside.state_count; i++) {
        if (outside.states[i].uid == 0x0200) {
            TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLight::OFF),
                                    outside.states[i].function_code);
        }
        if (outside.states[i].uid == 0x0201) {
            TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLock::LOCK),
                                    outside.states[i].function_code);
        }
    }

    /* Sleep dims rather than switching off. */
    RoomMode sleep;
    modes().loadMode(room, MODE_ID_SLEEP, sleep);
    for (uint8_t i = 0; i < sleep.state_count; i++) {
        if (sleep.states[i].uid == 0x0200) {
            TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLight::SET_BRIGHTNESS),
                                    sleep.states[i].function_code);
            TEST_ASSERT_EQUAL_UINT8(10, sleep.states[i].params[0]);
        }
    }
}

static void test_seed_does_not_clobber_an_edited_builtin(void) {
    const uint16_t room = rooms().create("Bedroom");
    const uint8_t on[6] = {1, 70, 0, 0, 0, 0};
    addDevice(0x0200, DeviceType::LIGHT, room, on, 6);

    modes().seedBuiltIns(room);
    /* User edits "Sleep" to be brighter. */
    RoomMode sleep;
    modes().loadMode(room, MODE_ID_SLEEP, sleep);
    sleep.states[0].params[0] = 55;
    modes().saveMode(sleep);

    /* Seeding again must leave that alone. */
    modes().seedBuiltIns(room);
    RoomMode after;
    modes().loadMode(room, MODE_ID_SLEEP, after);
    TEST_ASSERT_EQUAL_UINT8(55, after.states[0].params[0]);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Overrides and snap-back
 * ═══════════════════════════════════════════════════════════════════════════ */

/** Set up a room in a known mode with one light. @return the mode id. */
static uint16_t roomInMode(uint16_t& room_out) {
    room_out             = rooms().create("Kitchen");
    const uint8_t off[6] = {0, 0, 0, 0, 0, 0};
    addDevice(0x0200, DeviceType::LIGHT, room_out, off, 6);

    uint16_t id = 0;
    modes().recordMode(room_out, 0, "Outside", &id); /* light target = OFF */
    modes().applyMode(room_out, id);
    resetCapture();
    return id;
}

static void test_user_command_records_an_override(void) {
    uint16_t room = 0;
    roomInMode(room);
    TEST_ASSERT_EQUAL_UINT16(0, modes().overrideCount(room));

    /* User turns the light on while "Outside" is active. */
    const uint8_t level[1] = {80};
    modes().noteUserCommand(0x0200, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), level, 1);

    TEST_ASSERT_TRUE(modes().isOverridden(0x0200));
    TEST_ASSERT_EQUAL_UINT16(1, modes().overrideCount(room));
}

static void test_returning_to_target_clears_the_override(void) {
    /*
     * If a user turns the light back off by hand, it matches the mode again.
     * Still counting it as drifted would make "1 device differs from Outside"
     * permanently and wrongly true.
     */
    uint16_t room = 0;
    roomInMode(room);

    const uint8_t level[1] = {80};
    modes().noteUserCommand(0x0200, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), level, 1);
    TEST_ASSERT_TRUE(modes().isOverridden(0x0200));

    modes().noteUserCommand(0x0200, static_cast<uint8_t>(FnLight::OFF), nullptr, 0);
    TEST_ASSERT_FALSE(modes().isOverridden(0x0200));
    TEST_ASSERT_EQUAL_UINT16(0, modes().overrideCount(room));
}

static void test_repeated_override_does_not_duplicate(void) {
    uint16_t room = 0;
    roomInMode(room);

    const uint8_t a[1] = {80};
    const uint8_t b[1] = {40};
    modes().noteUserCommand(0x0200, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), a, 1);
    modes().noteUserCommand(0x0200, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), b, 1);
    TEST_ASSERT_EQUAL_UINT16(1, modes().overrideCount(room));
}

static void test_snap_back_restores_the_mode(void) {
    uint16_t room = 0;
    roomInMode(room);

    const uint8_t level[1] = {80};
    modes().noteUserCommand(0x0200, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), level, 1);
    TEST_ASSERT_EQUAL_UINT16(1, modes().overrideCount(room));
    resetCapture();

    uint8_t commanded = 0;
    TEST_ASSERT_EQUAL_INT(ESP_OK, modes().snapBack(room, &commanded));
    TEST_ASSERT_EQUAL_UINT8(1, commanded);

    /* The light is commanded back to the mode's target, and the drift note
     * is cleared. */
    const MessagePacket* cmd = cmdFor(0x0200);
    TEST_ASSERT_NOT_NULL(cmd);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(FnLight::OFF), cmd->function_code);
    TEST_ASSERT_EQUAL_UINT16(0, modes().overrideCount(room));
    TEST_ASSERT_FALSE(modes().isOverridden(0x0200));
}

static void test_applying_a_mode_clears_overrides(void) {
    uint16_t room     = 0;
    const uint16_t id = roomInMode(room);

    const uint8_t level[1] = {80};
    modes().noteUserCommand(0x0200, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), level, 1);
    TEST_ASSERT_EQUAL_UINT16(1, modes().overrideCount(room));

    modes().applyMode(room, id);
    TEST_ASSERT_EQUAL_UINT16(0, modes().overrideCount(room));
}

static void test_no_active_mode_means_no_overrides(void) {
    /* A device in a room with no mode applied cannot drift from anything. */
    const uint16_t room  = rooms().create("Loft");
    const uint8_t off[6] = {0, 0, 0, 0, 0, 0};
    addDevice(0x0200, DeviceType::LIGHT, room, off, 6);

    const uint8_t level[1] = {80};
    modes().noteUserCommand(0x0200, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), level, 1);
    TEST_ASSERT_FALSE(modes().isOverridden(0x0200));
}

static void test_roomless_device_is_never_overridden(void) {
    const uint8_t off[6] = {0, 0, 0, 0, 0, 0};
    addDevice(0x0200, DeviceType::LIGHT, UID_NONE, off, 6);
    const uint8_t level[1] = {80};
    modes().noteUserCommand(0x0200, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), level, 1);
    TEST_ASSERT_FALSE(modes().isOverridden(0x0200));
}

static void test_snap_back_without_a_mode(void) {
    const uint16_t room = rooms().create("Bare");
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, modes().snapBack(room));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, modes().snapBack(0x0999));
}

static void test_overrides_are_per_room(void) {
    uint16_t kitchen = 0;
    roomInMode(kitchen);

    const uint16_t lounge = rooms().create("Lounge");
    const uint8_t off[6]  = {0, 0, 0, 0, 0, 0};
    addDevice(0x0300, DeviceType::LIGHT, lounge, off, 6);
    uint16_t lid = 0;
    modes().recordMode(lounge, 0, "Lounge Off", &lid);
    modes().applyMode(lounge, lid);

    const uint8_t level[1] = {80};
    modes().noteUserCommand(0x0200, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), level, 1);
    modes().noteUserCommand(0x0300, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), level, 1);
    TEST_ASSERT_EQUAL_UINT16(1, modes().overrideCount(kitchen));
    TEST_ASSERT_EQUAL_UINT16(1, modes().overrideCount(lounge));

    /* Clearing one room must not touch the other. */
    modes().clearOverrides(kitchen);
    TEST_ASSERT_EQUAL_UINT16(0, modes().overrideCount(kitchen));
    TEST_ASSERT_EQUAL_UINT16(1, modes().overrideCount(lounge));
}

/* ─── Runner ─────────────────────────────────────────────────────────────── */

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_light_off_records_off_not_dim);
    RUN_TEST(test_light_on_records_level_and_colour);
    RUN_TEST(test_light_without_colour_falls_back_to_brightness);
    RUN_TEST(test_binary_types);
    RUN_TEST(test_blinds_capture_position);
    RUN_TEST(test_garage_snaps_to_open_or_closed);
    RUN_TEST(test_fan_speed);
    RUN_TEST(test_thermostat_captures_setpoint_as_float);
    RUN_TEST(test_sensors_are_not_controllable);
    RUN_TEST(test_short_status_is_refused);

    RUN_TEST(test_cache_records_and_ages);

    RUN_TEST(test_record_then_apply_round_trip);
    RUN_TEST(test_record_skips_sensors_and_uncached_devices);
    RUN_TEST(test_apply_skips_offline_devices_without_blocking);
    RUN_TEST(test_apply_unknown_mode);
    RUN_TEST(test_record_needs_a_real_room);
    RUN_TEST(test_modes_persist_and_are_deletable);
    RUN_TEST(test_two_rooms_keep_separate_modes);

    RUN_TEST(test_seed_builtins);
    RUN_TEST(test_seed_does_not_clobber_an_edited_builtin);

    RUN_TEST(test_user_command_records_an_override);
    RUN_TEST(test_returning_to_target_clears_the_override);
    RUN_TEST(test_repeated_override_does_not_duplicate);
    RUN_TEST(test_snap_back_restores_the_mode);
    RUN_TEST(test_applying_a_mode_clears_overrides);
    RUN_TEST(test_no_active_mode_means_no_overrides);
    RUN_TEST(test_roomless_device_is_never_overridden);
    RUN_TEST(test_snap_back_without_a_mode);
    RUN_TEST(test_overrides_are_per_room);

    return UNITY_END();
}
