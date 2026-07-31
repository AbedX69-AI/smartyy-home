/**
 * Offline command queue — the logic, with nothing React Native in it.
 *
 * WHY IT IS SEPARATE
 * ------------------
 * This lived inside `api/client.js`, wired straight to AsyncStorage and
 * `fetch`. That made it untestable without a device or a pile of mocks, which
 * is why the rule it exists to enforce — queue connectivity failures, never
 * queue server rejections — had never been verified.
 *
 * Storage and the sender are injected. `client.js` passes the real ones; the
 * tests pass a plain object and a function. Same pattern as the firmware's
 * doorbell and motion detector: push the rules somewhere they can be run.
 *
 * THE RULE
 * --------
 * A command is queued only when the *network* failed. `fetch` surfaces that as
 * a TypeError with no `.status`. A 4xx or 5xx means the server heard us and
 * said no — replaying that later would just fail again, and for something like
 * a rejected unlock, replaying it hours later is worse than dropping it.
 */

/** Oldest-first cap. A phone offline for a week should not replay a week of taps. */
export const MAX_QUEUED = 50;

/**
 * @param {object} storage  { getItem(k), setItem(k,v), removeItem(k) } — async.
 * @param {string} key      Storage key to persist under.
 */
export function createCommandQueue(storage, key = 'smartyy_cmdq') {
    async function load() {
        try {
            const raw = await storage.getItem(key);
            const parsed = JSON.parse(raw);
            return Array.isArray(parsed) ? parsed : [];
        } catch {
            // Corrupt or absent. Starting empty beats crashing on launch.
            return [];
        }
    }

    async function save(queue) {
        await storage.setItem(key, JSON.stringify(queue));
    }

    return {
        load,
        save,

        async count() {
            return (await load()).length;
        },

        async clear() {
            await save([]);
        },

        /** Add a command, dropping the oldest past the cap. Returns the new depth. */
        async enqueue(item) {
            const queue = await load();
            queue.push({ ...item, ts: item.ts ?? Date.now() });
            const trimmed = queue.slice(-MAX_QUEUED);
            await save(trimmed);
            return trimmed.length;
        },

        /**
         * Replay oldest-first.
         *
         * Stops at the first connectivity failure and keeps the rest for next
         * time. A server rejection drops that one command and continues — it
         * will never succeed, and blocking the queue behind it would strand
         * every command after it.
         *
         * @param {function} send  async (item) => void; throws on failure.
         * @returns {{sent:number, dropped:number, remaining:number}}
         */
        async flush(send) {
            let queue = await load();
            let sent = 0;
            let dropped = 0;

            while (queue.length) {
                const item = queue[0];
                try {
                    await send(item);
                    sent++;
                } catch (err) {
                    if (err?.status === undefined) {
                        // Still offline. Leave the queue as it is.
                        return { sent, dropped, remaining: queue.length };
                    }
                    dropped++;
                }
                queue = queue.slice(1);
                await save(queue);
            }

            return { sent, dropped, remaining: 0 };
        },
    };
}
