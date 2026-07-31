/**
 * The command vocabulary the app is allowed to send.
 *
 * WHY THIS FILE EXISTS
 * --------------------
 * The app was still speaking protocol v1: `SET_LEVEL` with a 0–255 level, and
 * `GARAGE_CLOSE`. v2 has neither. It has `SET_BRIGHTNESS` taking 0–100, and
 * the garage codes are plain `OPEN` / `CLOSE` / `STOP` scoped to the device
 * type. Those strings were scattered across four screens, so nothing failed
 * loudly when the protocol was rewritten — the app just sent words no device
 * understands.
 *
 * One table, one place to change, and a test that fails if a screen invents a
 * command that is not in it.
 *
 * These names mirror the `Fn*` enums in
 * `components/system/protocol/protocol_types.h`. Adding one here without
 * adding it there produces a command nothing will execute.
 */

/** Brightness is a percentage on the wire. It was 0–255 in v1. */
export const BRIGHTNESS_MAX = 100;

/** Commands grouped by the device type they apply to. */
export const COMMANDS = {
    light: ['ON', 'OFF', 'TOGGLE', 'SET_BRIGHTNESS', 'SET_RGB', 'SET_COLOR_TEMP'],
    outlet: ['ON', 'OFF', 'TOGGLE'],
    switch: ['ON', 'OFF', 'TOGGLE'],
    garage: ['OPEN', 'CLOSE', 'STOP'],
    lock: ['LOCK', 'UNLOCK'],
    fan: ['ON', 'OFF', 'SET_SPEED'],
    doorbell: ['STREAM_ON', 'STREAM_OFF', 'SNAPSHOT', 'ANSWER', 'HANG_UP', 'RELEASE_DOOR'],
};

/** Every valid command, flattened. */
export const ALL_COMMANDS = [...new Set(Object.values(COMMANDS).flat())];

/**
 * Map a backend `device_type` string to its command group.
 * Returns null for types the app cannot drive (sensors report, they do not obey).
 */
export function commandGroupFor(deviceType) {
    switch (deviceType) {
        case 'smart_light':
            return 'light';
        case 'smart_socket':
            return 'outlet';
        case 'switch':
            return 'switch';
        case 'garage_door':
            return 'garage';
        case 'lock':
            return 'lock';
        case 'fan':
            return 'fan';
        case 'intercom':
            return 'doorbell';
        default:
            return null;
    }
}

/** Commands valid for a device type. Empty array if it takes none. */
export function commandsFor(deviceType) {
    const group = commandGroupFor(deviceType);
    return group ? COMMANDS[group] : [];
}

/** True if `cmd` is something this device type actually accepts. */
export function isValidCommand(deviceType, cmd) {
    return commandsFor(deviceType).includes(cmd);
}

/**
 * Clamp a brightness to the wire range.
 *
 * Anything out of range is a bug rather than a preference, but clamping beats
 * sending a device a number it will reject — the user sees the light move
 * instead of nothing happening.
 */
export function clampBrightness(value) {
    const n = Math.round(Number(value));
    if (!Number.isFinite(n)) return 0;
    if (n < 0) return 0;
    if (n > BRIGHTNESS_MAX) return BRIGHTNESS_MAX;
    return n;
}

/** Build the params object for a brightness change. */
export function brightnessParams(value) {
    return { brightness: clampBrightness(value) };
}
