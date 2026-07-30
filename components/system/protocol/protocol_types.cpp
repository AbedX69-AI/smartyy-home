/*
 * =============================================================================
 * FILE:        protocol_types.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * =============================================================================
 *
 * Protocol v2 — human-readable names for wire enumerations.
 *
 * Logging only. Kept out of the headers so the string tables land in flash
 * once rather than in every translation unit that includes the protocol.
 * Every function returns a valid pointer for any input, so callers may pass
 * a value straight off the wire without validating it first.
 *
 * =============================================================================
 */

#include "protocol_types.h"
#include "protocol_packet.h"

const char* deviceTypeName(DeviceType type) {
    switch (type) {
        case DeviceType::UNKNOWN:
            return "UNKNOWN";
        case DeviceType::LIGHT:
            return "LIGHT";
        case DeviceType::SENSOR:
            return "SENSOR";
        case DeviceType::SWITCH:
            return "SWITCH";
        case DeviceType::OUTLET:
            return "OUTLET";
        case DeviceType::THERMOSTAT:
            return "THERMOSTAT";
        case DeviceType::GARAGE_DOOR:
            return "GARAGE_DOOR";
        case DeviceType::LOCK:
            return "LOCK";
        case DeviceType::CAMERA:
            return "CAMERA";
        case DeviceType::DOORBELL:
            return "DOORBELL";
        case DeviceType::SPEAKER:
            return "SPEAKER";
        case DeviceType::BLINDS:
            return "BLINDS";
        case DeviceType::FAN:
            return "FAN";
        case DeviceType::HEATER:
            return "HEATER";
        case DeviceType::HUMIDIFIER:
            return "HUMIDIFIER";
        case DeviceType::ROOM_CONTROLLER:
            return "ROOM_CONTROLLER";
        case DeviceType::MAIN_CONTROLLER:
            return "MAIN_CONTROLLER";
    }
    return "INVALID";
}

/** Universal codes, checked before the per-type tables. */
static const char* commonFunctionName(uint8_t fn) {
    switch (static_cast<FnCommon>(fn)) {
        case FnCommon::PING:
            return "PING";
        case FnCommon::IDENTIFY:
            return "IDENTIFY";
        case FnCommon::REBOOT:
            return "REBOOT";
        case FnCommon::FACTORY_RESET:
            return "FACTORY_RESET";
        case FnCommon::SET_NAME:
            return "SET_NAME";
        case FnCommon::OTA_CHECK:
            return "OTA_CHECK";
        case FnCommon::WAKE_POLL:
            return "WAKE_POLL";
        case FnCommon::SUPPRESS_BEAT:
            return "SUPPRESS_BEAT";
        case FnCommon::RESUME_BEAT:
            return "RESUME_BEAT";
        case FnCommon::PAIR_DEVICE:
            return "PAIR_DEVICE";
        case FnCommon::QUERY_STATE:
            return "QUERY_STATE";
        case FnCommon::STATE_RESPONSE:
            return "STATE_RESPONSE";
    }
    return nullptr;
}

const char* functionName(DeviceType type, uint8_t fn) {
    /* Universal codes (0xE0-0xFF) outrank the per-type tables. */
    const char* common = commonFunctionName(fn);
    if (common != nullptr) {
        return common;
    }

    switch (type) {
        case DeviceType::LIGHT:
            switch (static_cast<FnLight>(fn)) {
                case FnLight::ON:
                    return "ON";
                case FnLight::OFF:
                    return "OFF";
                case FnLight::SET_BRIGHTNESS:
                    return "SET_BRIGHTNESS";
                case FnLight::SET_RGB:
                    return "SET_RGB";
                case FnLight::SET_COLOR_TEMP:
                    return "SET_COLOR_TEMP";
                case FnLight::TOGGLE:
                    return "TOGGLE";
                case FnLight::SET_LEVEL_RGB:
                    return "SET_LEVEL_RGB";
                case FnLight::FADE_TO:
                    return "FADE_TO";
            }
            break;

        case DeviceType::SENSOR:
            switch (static_cast<FnSensor>(fn)) {
                case FnSensor::READ_TEMPERATURE:
                    return "READ_TEMPERATURE";
                case FnSensor::READ_HUMIDITY:
                    return "READ_HUMIDITY";
                case FnSensor::READ_MOTION:
                    return "READ_MOTION";
                case FnSensor::READ_LIGHT_LEVEL:
                    return "READ_LIGHT_LEVEL";
                case FnSensor::READ_CO2:
                    return "READ_CO2";
                case FnSensor::READ_PRESSURE:
                    return "READ_PRESSURE";
                case FnSensor::REPORT_CLIMATE:
                    return "REPORT_CLIMATE";
                case FnSensor::REPORT_MOTION:
                    return "REPORT_MOTION";
                case FnSensor::REPORT_LIGHT:
                    return "REPORT_LIGHT";
            }
            break;

        case DeviceType::SWITCH:
            switch (static_cast<FnSwitch>(fn)) {
                case FnSwitch::ON:
                    return "ON";
                case FnSwitch::OFF:
                    return "OFF";
                case FnSwitch::TOGGLE:
                    return "TOGGLE";
            }
            break;

        case DeviceType::OUTLET:
            switch (static_cast<FnOutlet>(fn)) {
                case FnOutlet::ON:
                    return "ON";
                case FnOutlet::OFF:
                    return "OFF";
                case FnOutlet::TOGGLE:
                    return "TOGGLE";
                case FnOutlet::READ_POWER:
                    return "READ_POWER";
            }
            break;

        case DeviceType::THERMOSTAT:
            switch (static_cast<FnThermostat>(fn)) {
                case FnThermostat::SET_SETPOINT:
                    return "SET_SETPOINT";
                case FnThermostat::SET_MODE:
                    return "SET_MODE";
            }
            break;

        case DeviceType::GARAGE_DOOR:
            switch (static_cast<FnGarage>(fn)) {
                case FnGarage::OPEN:
                    return "OPEN";
                case FnGarage::CLOSE:
                    return "CLOSE";
                case FnGarage::STOP:
                    return "STOP";
            }
            break;

        case DeviceType::LOCK:
            switch (static_cast<FnLock>(fn)) {
                case FnLock::LOCK:
                    return "LOCK";
                case FnLock::UNLOCK:
                    return "UNLOCK";
            }
            break;

        case DeviceType::CAMERA:
            switch (static_cast<FnCamera>(fn)) {
                case FnCamera::STREAM_ON:
                    return "STREAM_ON";
                case FnCamera::STREAM_OFF:
                    return "STREAM_OFF";
                case FnCamera::SNAPSHOT:
                    return "SNAPSHOT";
            }
            break;

        case DeviceType::DOORBELL:
            switch (static_cast<FnDoorbell>(fn)) {
                case FnDoorbell::STREAM_ON:
                    return "STREAM_ON";
                case FnDoorbell::STREAM_OFF:
                    return "STREAM_OFF";
                case FnDoorbell::SNAPSHOT:
                    return "SNAPSHOT";
                case FnDoorbell::ANSWER:
                    return "ANSWER";
                case FnDoorbell::HANG_UP:
                    return "HANG_UP";
                case FnDoorbell::RELEASE_DOOR:
                    return "RELEASE_DOOR";
                case FnDoorbell::SET_CHIME:
                    return "SET_CHIME";
                case FnDoorbell::REPORT_RING:
                    return "REPORT_RING";
                case FnDoorbell::REPORT_MOTION:
                    return "REPORT_MOTION";
            }
            break;

        case DeviceType::SPEAKER:
            switch (static_cast<FnSpeaker>(fn)) {
                case FnSpeaker::PLAY:
                    return "PLAY";
                case FnSpeaker::STOP:
                    return "STOP";
                case FnSpeaker::SET_VOLUME:
                    return "SET_VOLUME";
            }
            break;

        case DeviceType::BLINDS:
            switch (static_cast<FnBlinds>(fn)) {
                case FnBlinds::OPEN:
                    return "OPEN";
                case FnBlinds::CLOSE:
                    return "CLOSE";
                case FnBlinds::SET_POSITION:
                    return "SET_POSITION";
                case FnBlinds::STOP:
                    return "STOP";
            }
            break;

        /* FAN, HEATER and HUMIDIFIER share the FnFan table. */
        case DeviceType::FAN:
        case DeviceType::HEATER:
        case DeviceType::HUMIDIFIER:
            switch (static_cast<FnFan>(fn)) {
                case FnFan::ON:
                    return "ON";
                case FnFan::OFF:
                    return "OFF";
                case FnFan::SET_SPEED:
                    return "SET_SPEED";
            }
            break;

        case DeviceType::ROOM_CONTROLLER:
        case DeviceType::MAIN_CONTROLLER:
            switch (static_cast<FnController>(fn)) {
                case FnController::APPLY_MODE:
                    return "APPLY_MODE";
                case FnController::RECORD_MODE:
                    return "RECORD_MODE";
                case FnController::CLEAR_OVERRIDES:
                    return "CLEAR_OVERRIDES";
                case FnController::FORWARD:
                    return "FORWARD";
                case FnController::REQUEST_LIST:
                    return "REQUEST_LIST";
            }
            break;

        case DeviceType::UNKNOWN:
            break;
    }
    return "FN_?";
}

const char* ackStatusName(AckStatus status) {
    switch (status) {
        case AckStatus::OK:
            return "OK";
        case AckStatus::FAIL:
            return "FAIL";
        case AckStatus::UNKNOWN_FN:
            return "UNKNOWN_FN";
        case AckStatus::BUSY:
            return "BUSY";
        case AckStatus::NOT_SUPPORTED:
            return "NOT_SUPPORTED";
        case AckStatus::BAD_PARAMS:
            return "BAD_PARAMS";
        case AckStatus::WRONG_TYPE:
            return "WRONG_TYPE";
        case AckStatus::UNAUTHORISED:
            return "UNAUTHORISED";
    }
    return "ACK_?";
}

const char* transportName(Transport t) {
    switch (t) {
        case Transport::ESPNOW:
            return "ESP-NOW";
        case Transport::BLE:
            return "BLE";
        case Transport::WIFI:
            return "WiFi";
        case Transport::LORA:
            return "LoRa";
        case Transport::ZIGBEE:
            return "Zigbee";
        case Transport::COUNT:
            break;
    }
    return "TRANSPORT_?";
}

const char* protoParseName(ProtoParse r) {
    switch (r) {
        case ProtoParse::OK:
            return "OK";
        case ProtoParse::TOO_SHORT:
            return "TOO_SHORT";
        case ProtoParse::BAD_MAGIC:
            return "BAD_MAGIC";
        case ProtoParse::BAD_VERSION:
            return "BAD_VERSION";
        case ProtoParse::UNKNOWN_TYPE:
            return "UNKNOWN_TYPE";
        case ProtoParse::LENGTH_MISMATCH:
            return "LENGTH_MISMATCH";
    }
    return "PARSE_?";
}
