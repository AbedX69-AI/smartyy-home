/**
 * Circadian brightness curve — time of day to a light level.
 *
 * Returns 0–100, matching protocol v2's `SET_BRIGHTNESS`. It used to return
 * 0–255 and its comment cited v1's `SET_LEVEL` payload, which no longer
 * exists; every caller then divided by 255 to show a percentage, so the
 * numbers looked right while the command was unusable.
 *
 * Pure function, so the UI and the scheduler cannot disagree about what
 * "now" should look like.
 */
// Explicit extension: Metro resolves either form, node's ESM loader only
// resolves this one, and these modules are covered by tests/ under node.
import { BRIGHTNESS_MAX } from './commands.js';

/** Overnight floor. Enough to not be pitch dark, low enough to sleep through. */
const NIGHT = 3;

/** Evening wind-down level. */
const EVENING = 16;

export function circadianLevel(date = new Date()) {
    const h = date.getHours() + date.getMinutes() / 60;

    if (h < 6) return NIGHT; // deep night
    if (h < 8) return Math.round(NIGHT + ((h - 6) / 2) * (BRIGHTNESS_MAX - NIGHT)); // sunrise ramp
    if (h < 18) return BRIGHTNESS_MAX; // full daylight
    if (h < 22) return Math.round(BRIGHTNESS_MAX - ((h - 18) / 4) * (BRIGHTNESS_MAX - EVENING));
    return EVENING; // wind-down
}
