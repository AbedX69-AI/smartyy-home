/**
 * Error handling helpers for failures the UI deliberately does not surface.
 *
 * WHY THIS EXISTS
 * ---------------
 * The app was full of `catch (e) {}`. Swallowing is often the right call — a
 * background device refresh that fails because the phone briefly lost signal
 * should not throw a modal at the user — but a bare empty catch also hides
 * genuine bugs, and there is no way to tell the two apart while debugging.
 *
 * `swallow()` keeps the user-facing behaviour identical while making the
 * failure visible in development.
 */

/**
 * Absorb an error that is safe to ignore, logging it in development.
 *
 * Use this only where failing quietly is a deliberate product decision. If the
 * user needs to know something went wrong, surface it instead.
 *
 * @param {unknown} err      The caught error.
 * @param {string}  context  Where it happened, e.g. 'refreshDevices'.
 */
export function swallow(err, context) {
    if (typeof __DEV__ !== 'undefined' && __DEV__) {
        console.warn(`[swallowed:${context}]`, err?.message ?? err);
    }
}

/**
 * Run @p fn and swallow any rejection.
 *
 * For the common `try { await thing(); } catch { }` shape, which reads badly
 * inline and is easy to get wrong.
 *
 * @param {() => Promise<unknown>} fn
 * @param {string} context
 * @returns {Promise<boolean>} true if it completed without throwing.
 */
export async function attempt(fn, context) {
    try {
        await fn();
        return true;
    } catch (err) {
        swallow(err, context);
        return false;
    }
}

/**
 * Turn an error into something worth showing a user.
 *
 * Network stacks produce messages like "Network request failed", which tells
 * the user nothing actionable. Anything unrecognised becomes a generic line
 * rather than leaking a stack trace into the UI.
 *
 * @param {unknown} err
 * @param {string}  fallback
 * @returns {string}
 */
export function userMessage(err, fallback = 'Something went wrong. Please try again.') {
    const raw = err?.message;
    if (!raw) return fallback;
    if (/network request failed|fetch failed|timeout/i.test(raw)) {
        return 'Cannot reach the server. Check your connection.';
    }
    if (/401|unauthor/i.test(raw)) {
        return 'Your session expired. Please sign in again.';
    }
    return raw.length < 120 ? raw : fallback;
}
