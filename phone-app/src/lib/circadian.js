/** Circadian brightness curve — maps time of day to a light level (0–255,
 *  matching the firmware's SET_LEVEL payload). Bright through midday, a gentle
 *  evening dim, low overnight. Pure function so the UI and the scheduler agree. */
export function circadianLevel(date = new Date()) {
  const h = date.getHours() + date.getMinutes() / 60;
  if (h < 6) return 8;                                    // deep night
  if (h < 8) return Math.round(8 + ((h - 6) / 2) * (255 - 8));    // sunrise ramp
  if (h < 18) return 255;                                 // full daylight
  if (h < 22) return Math.round(255 - ((h - 18) / 4) * (255 - 40)); // evening dim
  return 20;                                              // wind-down
}
