/**
 * Offline command queue.
 *
 * The rule this file exists to prove: a command is queued when the *network*
 * failed, and never when the server said no. That distinction had never been
 * verified — the logic was welded to AsyncStorage inside api/client.js, so
 * there was no way to run it.
 */
import { test } from 'node:test';
import assert from 'node:assert';

import { createCommandQueue, MAX_QUEUED } from '../src/lib/command-queue.js';

/** Minimal stand-in for AsyncStorage. */
function fakeStorage(initial = {}) {
    const data = { ...initial };
    return {
        data,
        async getItem(k) {
            return k in data ? data[k] : null;
        },
        async setItem(k, v) {
            data[k] = v;
        },
        async removeItem(k) {
            delete data[k];
        },
    };
}

/** An error the way `fetch` reports being offline: no .status. */
const offline = () => Object.assign(new Error('Network request failed'));

/** An error the way the API reports a rejection. */
const rejected = (status = 403) => Object.assign(new Error('Forbidden'), { status });

test('a new queue is empty', async () => {
    const q = createCommandQueue(fakeStorage());
    assert.equal(await q.count(), 0);
});

test('enqueue then flush sends in order', async () => {
    const q = createCommandQueue(fakeStorage());
    await q.enqueue({ uid: 'a', cmd: 'ON' });
    await q.enqueue({ uid: 'b', cmd: 'OFF' });

    const seen = [];
    const result = await q.flush(async (item) => seen.push(item.uid + ':' + item.cmd));

    assert.deepEqual(seen, ['a:ON', 'b:OFF']);
    assert.deepEqual(result, { sent: 2, dropped: 0, remaining: 0 });
    assert.equal(await q.count(), 0);
});

test('a connectivity failure stops the flush and keeps the rest', async () => {
    const q = createCommandQueue(fakeStorage());
    await q.enqueue({ uid: 'a', cmd: 'ON' });
    await q.enqueue({ uid: 'b', cmd: 'OFF' });
    await q.enqueue({ uid: 'c', cmd: 'ON' });

    let calls = 0;
    const result = await q.flush(async () => {
        calls++;
        if (calls === 2) throw offline();
    });

    assert.equal(result.sent, 1);
    assert.equal(result.remaining, 2, 'b and c must survive for the next attempt');
    assert.equal(await q.count(), 2);
});

test('a server rejection drops that command and continues', async () => {
    // It will never succeed. Blocking the queue behind it would strand
    // everything after it forever.
    const q = createCommandQueue(fakeStorage());
    await q.enqueue({ uid: 'a', cmd: 'BOGUS' });
    await q.enqueue({ uid: 'b', cmd: 'ON' });

    const sent = [];
    const result = await q.flush(async (item) => {
        if (item.cmd === 'BOGUS') throw rejected(400);
        sent.push(item.uid);
    });

    assert.deepEqual(sent, ['b']);
    assert.deepEqual(result, { sent: 1, dropped: 1, remaining: 0 });
});

test('the queue is capped, keeping the newest', async () => {
    const q = createCommandQueue(fakeStorage());
    for (let i = 0; i < MAX_QUEUED + 10; i++) {
        await q.enqueue({ uid: 'd', cmd: `C${i}` });
    }
    assert.equal(await q.count(), MAX_QUEUED);

    const seen = [];
    await q.flush(async (item) => seen.push(item.cmd));
    assert.equal(seen[0], 'C10', 'oldest ten dropped');
    assert.equal(seen[seen.length - 1], `C${MAX_QUEUED + 9}`);
});

test('corrupt stored data is treated as empty rather than crashing', async () => {
    // This runs at app launch. Throwing here would be an unopenable app.
    const q = createCommandQueue(fakeStorage({ smartyy_cmdq: 'not json{{{' }));
    assert.equal(await q.count(), 0);
    await q.enqueue({ uid: 'a', cmd: 'ON' });
    assert.equal(await q.count(), 1);
});

test('a stored value that is valid JSON but not an array is treated as empty', async () => {
    const q = createCommandQueue(fakeStorage({ smartyy_cmdq: '{"oops":true}' }));
    assert.equal(await q.count(), 0);
});

test('entries carry a timestamp', async () => {
    const storage = fakeStorage();
    const q = createCommandQueue(storage);
    await q.enqueue({ uid: 'a', cmd: 'ON' });
    const [item] = JSON.parse(storage.data.smartyy_cmdq);
    assert.equal(typeof item.ts, 'number');
});

test('flushing an empty queue is a no-op', async () => {
    const q = createCommandQueue(fakeStorage());
    let called = false;
    const result = await q.flush(async () => {
        called = true;
    });
    assert.equal(called, false);
    assert.deepEqual(result, { sent: 0, dropped: 0, remaining: 0 });
});

test('persisted progress survives a flush that stops midway', async () => {
    // If the app is killed after a partial flush, the sent commands must not
    // be replayed on next launch.
    const storage = fakeStorage();
    const q = createCommandQueue(storage);
    await q.enqueue({ uid: 'a', cmd: 'ON' });
    await q.enqueue({ uid: 'b', cmd: 'OFF' });

    let calls = 0;
    await q.flush(async () => {
        calls++;
        if (calls === 2) throw offline();
    });

    const fresh = createCommandQueue(storage);
    const remaining = JSON.parse(storage.data.smartyy_cmdq);
    assert.equal(remaining.length, 1);
    assert.equal(remaining[0].uid, 'b');
    assert.equal(await fresh.count(), 1);
});
