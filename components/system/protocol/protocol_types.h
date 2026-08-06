/*
 * =============================================================================
 * FILE:        protocol_types.h
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x)
 * =============================================================================
 *
 * Protocol v2 — type codes, function codes and shared enumerations.
 *
 * This header is pure declarations: no state, no allocation, no ESP-IDF calls.
 * It is safe to include from host-side unit tests.
 *
 * =============================================================================
 * WHY V2 EXISTS
 * =============================================================================
 *
 * v1 addressed devices by 6-byte MAC and carried a 32-byte packet. That meant
 * every message spent 12 of its 32 bytes on addressing, the registry had to
 * store MACs everywhere, and a replaced device changed identity.
 *
 * v2 addresses devices by a 2-byte UID that survives hardware replacement, and
 * splits "what kind of device is this" (DeviceType) from "what should it do"
 * (a per-type function code). A controller can therefore validate a command
 * against the target's declared type before sending it.
 *
 *     v1:  [magic 4][type 1][cmd 1][seq 2][src MAC 6][dst MAC 6][len 1]
 *          [status 1][payload 10]                              = 32 bytes
 *
 *     v2:  [magic 2][ptype 1][ver 1][src UID 2][dst UID 2][dtype 1]
 *          [func 1][seq 1][len 1][params 10]                   = 22 bytes
 *
 * =============================================================================
 */

#ifndef PROTOCOL_TYPES_H
#define PROTOCOL_TYPES_H

#include <cstdint>

/* ─── Wire constants ─────────────────────────────────────────────────────── */

/** Sync bytes that open every v2 frame. */
#define PROTO_MAGIC_0 0xAA
#define PROTO_MAGIC_1 0x55

/** Protocol version carried in every frame. Bumped on wire-breaking changes. */
#define PROTO_VERSION 0x02

/** Bytes of parameter space in a MessagePacket. Fits two float32 readings. */
#define PROTO_PARAM_MAX 10

/** Reserved UID meaning "everyone" on send, "unassigned" on announce. */
#define UID_BROADCAST 0x0000

/** Reserved UID meaning "no room" / "not assigned to a room controller". */
#define UID_NONE 0xFFFF

/** Lowest UID a controller will auto-assign to a non-controller device. */
#define UID_DEVICE_FIRST 0x0100

/** Highest assignable UID. */
#define UID_MAX 0xFFFE

/** UIDs below this are reserved for controllers (main + room). */
#define UID_CONTROLLER_LAST 0x00FF

/**
 * The main house controller. There is exactly one, so it takes the first
 * controller UID rather than being allocated one - a device needs somewhere
 * to send its first heartbeat before anyone has told it who is in charge.
 * Room controllers are allocated from 0x0002 upward.
 */
#define UID_MAIN_CONTROLLER 0x0001

/* ─── Packet discriminator ───────────────────────────────────────────────── */

/**
 * @brief Identifies which struct follows the 4-byte preamble.
 *
 * Byte 2 of every frame. v1 had no equivalent field, which made the four
 * packet shapes ambiguous on the wire — a receiver could not tell a heartbeat
 * from a command without guessing at length.
 */
enum class PacketType : uint8_t {
    MESSAGE     = 0x01,  ///< Command / query / state report (MessagePacket)
    ACK         = 0x02,  ///< Acknowledgement of a MessagePacket (AckPacket)
    ANNOUNCE    = 0x03,  ///< "I exist, I am unpaired" (AnnouncementPacket)
    HEARTBEAT   = 0x04,  ///< Periodic status (HeartbeatPacket)
    DEVICE_LIST = 0x05,  ///< Room controller -> main, its local devices
};

/* ─── Device types ───────────────────────────────────────────────────────── */

/**
 * @brief What a device *is*. Determines which function-code table applies.
 *
 * Values are wire-visible; never renumber an existing entry.
 */
enum class DeviceType : uint8_t {
    UNKNOWN         = 0x00,
    LIGHT           = 0x01,
    SENSOR          = 0x02,
    SWITCH          = 0x03,
    OUTLET          = 0x04,
    THERMOSTAT      = 0x05,
    GARAGE_DOOR     = 0x06,
    LOCK            = 0x07,
    CAMERA          = 0x08,
    SPEAKER         = 0x09,
    BLINDS          = 0x0A,
    FAN             = 0x0B,
    HEATER          = 0x0C,
    HUMIDIFIER      = 0x0D,
    DOORBELL        = 0x0E,
    ROOM_CONTROLLER = 0xFE,
    MAIN_CONTROLLER = 0xFF,
};

/* ─── Function codes ─────────────────────────────────────────────────────── */
/*
 * Function codes are namespaced by device type: FnLight::ON and FnLock::LOCK
 * are both 0x01 and that is fine, because the packet carries device_type
 * alongside function_code.
 *
 * Codes 0xE0-0xFF are reserved as *universal* functions valid for every
 * device type — see FnCommon below. Never reuse those in a per-type table.
 */

/** Functions every device must implement, whatever its type. */
enum class FnCommon : uint8_t {
    PING           = 0xE0,  ///< Expect an ACK. No params.
    IDENTIFY       = 0xE1,  ///< Blink/beep so a human can find it.
    REBOOT         = 0xE2,
    FACTORY_RESET  = 0xE3,  ///< Erase UID + config, return to pairing.
    SET_NAME       = 0xE4,  ///< params = up to 10 chars, chunked.
    OTA_CHECK      = 0xE5,  ///< Poll for a firmware update.
    WAKE_POLL      = 0xFA,  ///< Broadcast "are you awake?" -> resume beats.
    SUPPRESS_BEAT  = 0xFB,  ///< Controller -> device: stop heartbeating.
    RESUME_BEAT    = 0xFC,  ///< Controller -> device: heartbeat again.
    PAIR_DEVICE    = 0xFE,  ///< params = [uid_lo,uid_hi,room_lo,room_hi]
    QUERY_STATE    = 0xF0,  ///< Ask for a STATE_RESPONSE.
    STATE_RESPONSE = 0xF1,  ///< Reply to QUERY_STATE; payload per type.
};

/** LIGHT (0x01) */
enum class FnLight : uint8_t {
    ON             = 0x01,
    OFF            = 0x02,
    SET_BRIGHTNESS = 0x03,  ///< params[0] = 0-100 (%)
    SET_RGB        = 0x04,  ///< params[0..2] = R,G,B
    SET_COLOR_TEMP = 0x05,  ///< params[0] = 0-100 (0=2700K, 100=6500K)
    TOGGLE         = 0x06,
    SET_LEVEL_RGB  = 0x07,  ///< params[0]=brightness, params[1..3]=RGB
    FADE_TO        = 0x08,  ///< params[0]=brightness, params[1..2]=ms LE
};
/* STATE_RESPONSE payload (6B): [on,brightness,r,g,b,color_temp] */

/** SENSOR (0x02) */
enum class FnSensor : uint8_t {
    READ_TEMPERATURE = 0x01,
    READ_HUMIDITY    = 0x02,
    READ_MOTION      = 0x03,
    READ_LIGHT_LEVEL = 0x04,
    READ_CO2         = 0x05,
    READ_PRESSURE    = 0x06,
    REPORT_CLIMATE   = 0x10,  ///< params[0..3]=temp f32, [4..7]=humidity f32
    REPORT_MOTION    = 0x11,  ///< params[0] = 0/1
    REPORT_LIGHT     = 0x12,  ///< params[0..3] = lux f32
};
/*
 * STATE_RESPONSE payload (10B):
 *   [0..3] temperature °C  float32 LE
 *   [4..7] humidity   %RH  float32 LE
 *   [8]    motion 0/1
 *   [9]    light level 0-100
 */

/** SWITCH (0x03) */
enum class FnSwitch : uint8_t {
    ON     = 0x01,
    OFF    = 0x02,
    TOGGLE = 0x03,
};
/* STATE_RESPONSE payload (1B): [on] */

/** OUTLET (0x04) */
enum class FnOutlet : uint8_t {
    ON         = 0x01,
    OFF        = 0x02,
    TOGGLE     = 0x03,
    READ_POWER = 0x04,
};
/* STATE_RESPONSE payload (5B): [on][power_watts float32 LE] */

/** THERMOSTAT (0x05) */
enum class FnThermostat : uint8_t {
    SET_SETPOINT = 0x01,  ///< params[0..3] = °C float32 LE
    SET_MODE     = 0x02,  ///< params[0] = ThermostatMode
};
/* STATE_RESPONSE payload (9B): [setpoint f32][current f32][mode] */

/** Thermostat operating mode, used in SET_MODE params[0]. */
enum class ThermostatMode : uint8_t { HEAT = 0, COOL = 1, AUTO = 2, OFF = 3 };

/** GARAGE_DOOR (0x06) */
enum class FnGarage : uint8_t {
    OPEN  = 0x01,
    CLOSE = 0x02,
    STOP  = 0x03,
};
/* STATE_RESPONSE payload (2B): [position 0-100][is_moving] */

/** LOCK (0x07) */
enum class FnLock : uint8_t {
    LOCK   = 0x01,
    UNLOCK = 0x02,
};
/* STATE_RESPONSE payload (2B): [is_locked][battery_percent] */

/** CAMERA (0x08) */
enum class FnCamera : uint8_t {
    STREAM_ON  = 0x01,
    STREAM_OFF = 0x02,
    SNAPSHOT   = 0x03,
};

/** SPEAKER (0x09) */
enum class FnSpeaker : uint8_t {
    PLAY       = 0x01,  ///< params[0..1] = track id LE
    STOP       = 0x02,
    SET_VOLUME = 0x03,  ///< params[0] = 0-100
};

/** BLINDS (0x0A) */
enum class FnBlinds : uint8_t {
    OPEN         = 0x01,
    CLOSE        = 0x02,
    SET_POSITION = 0x03,  ///< params[0] = 0-100 (%)
    STOP         = 0x04,
};

/** FAN (0x0B) */
enum class FnFan : uint8_t {
    ON        = 0x01,
    OFF       = 0x02,
    SET_SPEED = 0x03,  ///< params[0] = 0-100 (%)
};

/** DOORBELL (0x0E) — the outdoor intercom unit. */
enum class FnDoorbell : uint8_t {
    /* Controller -> doorbell */
    STREAM_ON    = 0x01,  ///< Start the MJPEG stream.
    STREAM_OFF   = 0x02,
    SNAPSHOT     = 0x03,  ///< Capture one still.
    ANSWER       = 0x04,  ///< Someone picked up: open the talk path.
    HANG_UP      = 0x05,
    RELEASE_DOOR = 0x06,  ///< Energise the strike. params[0..1] = ms LE.
    SET_CHIME    = 0x07,  ///< params[0] = 0 (mute) or 1 (chime).

    /* Doorbell -> controller (unsolicited) */
    REPORT_RING   = 0x10,  ///< params[0] = press count this session
    REPORT_MOTION = 0x11,  ///< params[0] = 0/1
};
/*
 * STATE_RESPONSE payload (6B):
 *   [0] ringing 0/1
 *   [1] streaming 0/1
 *   [2] motion 0/1
 *   [3] door released 0/1
 *   [4] chime enabled 0/1
 *   [5] talk path open 0/1
 */

/** ROOM_CONTROLLER (0xFE) / MAIN_CONTROLLER (0xFF) */
enum class FnController : uint8_t {
    APPLY_MODE      = 0x01,  ///< params[0..1] = mode id LE
    RECORD_MODE     = 0x02,  ///< params[0..1] = mode id LE
    CLEAR_OVERRIDES = 0x03,
    FORWARD         = 0x04,  ///< Encapsulated relay to a local device
    REQUEST_LIST    = 0x05,  ///< Main -> room: send me your device list
};

/* ─── ACK status ─────────────────────────────────────────────────────────── */

/** Result carried in an AckPacket. */
enum class AckStatus : uint8_t {
    OK            = 0x00,
    FAIL          = 0x01,
    UNKNOWN_FN    = 0x02,  ///< Function code not valid for this type
    BUSY          = 0x03,
    NOT_SUPPORTED = 0x04,
    BAD_PARAMS    = 0x05,  ///< param_len wrong for this function
    WRONG_TYPE    = 0x06,  ///< device_type did not match the receiver
    UNAUTHORISED  = 0x07,  ///< Sender is not this device's controller
};

/* ─── Transports ─────────────────────────────────────────────────────────── */

/**
 * @brief Transport index. Doubles as the fallback-chain priority order.
 *
 * Values are contiguous from 0 so they can index an array directly;
 * TRANSPORT_BIT() converts one to its supported_transports bitmask position.
 */
enum class Transport : uint8_t {
    ESPNOW = 0,
    BLE    = 1,
    WIFI   = 2,
    LORA   = 3,
    ZIGBEE = 4,
    COUNT  = 5,
};

/** Convert a Transport to its bit in a supported_transports bitmask. */
#define TRANSPORT_BIT(t) (static_cast<uint8_t>(1u << static_cast<uint8_t>(t)))

#define TRANSPORT_MASK_ESPNOW 0x01
#define TRANSPORT_MASK_BLE    0x02
#define TRANSPORT_MASK_WIFI   0x04
#define TRANSPORT_MASK_LORA   0x08
#define TRANSPORT_MASK_ZIGBEE 0x10

/* ─── Device state flags ─────────────────────────────────────────────────── */

#define STATE_OFFLINE     0x00
#define STATE_ONLINE      0x01
#define STATE_PAIRING     0x02
#define STATE_LOW_BATTERY 0x04
#define STATE_ERROR       0x08
#define STATE_OTA_READY   0x10
#define STATE_SUPPRESSED  0x20  ///< Heartbeat suppressed by controller

/**
 * The announcement's reserved bytes carry an install-code proof.
 *
 * A flag rather than "the bytes are non-zero": a real proof is four bytes of
 * HMAC output and is all-zero once every four billion times, and a device
 * whose nonce happened to hash that way would be unpairable until it rebooted.
 */
#define STATE_HAS_PROOF 0x40

/* ─── Helpers ────────────────────────────────────────────────────────────── */

/** True if @p uid may be assigned to a device (not broadcast, not sentinel). */
static inline bool uidIsAssignable(uint16_t uid) {
    return uid != UID_BROADCAST && uid != UID_NONE;
}

/** True if @p uid is in the range reserved for main/room controllers. */
static inline bool uidIsController(uint16_t uid) {
    return uid != UID_BROADCAST && uid <= UID_CONTROLLER_LAST;
}

/**
 * @brief True if (@p type, @p fn) carries data rather than requesting action.
 *
 * State reports go to the state handler and are never ACKed — the sender is
 * volunteering information, not asking for anything. Everything else is a
 * command and gets an ACK. Keeping this decision in one place stops the two
 * paths drifting apart as function codes are added.
 */
static inline bool fnIsStateReport(DeviceType type, uint8_t fn) {
    if (fn == static_cast<uint8_t>(FnCommon::STATE_RESPONSE)) {
        return true;
    }
    if (type == DeviceType::SENSOR) {
        return fn == static_cast<uint8_t>(FnSensor::REPORT_CLIMATE) ||
               fn == static_cast<uint8_t>(FnSensor::REPORT_MOTION) ||
               fn == static_cast<uint8_t>(FnSensor::REPORT_LIGHT);
    }
    if (type == DeviceType::DOORBELL) {
        return fn == static_cast<uint8_t>(FnDoorbell::REPORT_RING) ||
               fn == static_cast<uint8_t>(FnDoorbell::REPORT_MOTION);
    }
    return false;
}

/** Human-readable name for a DeviceType, for logs. Never returns nullptr. */
const char* deviceTypeName(DeviceType type);

/** Human-readable name for a function code in the context of @p type. */
const char* functionName(DeviceType type, uint8_t fn);

/** Human-readable name for an AckStatus. Never returns nullptr. */
const char* ackStatusName(AckStatus status);

/** Human-readable name for a Transport. Never returns nullptr. */
const char* transportName(Transport t);

#endif /* PROTOCOL_TYPES_H */
