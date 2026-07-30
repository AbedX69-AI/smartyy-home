/**
 * Admin panel API tests — node:test, zero extra dependencies.
 *
 * Device state arrives by mirroring the cloud backend's /fleet endpoint, so
 * the fleet-sync tests drive a mock cloud (tools/mock-cloud.js) rather than
 * mock hardware. This panel is not a device API — see
 * docs/architecture/BACKEND-BOUNDARY.md.
 *
 * Run:  npm test        (from admin-panel/)
 */
const { test, before, after } = require('node:test');
const assert = require('node:assert');
const os = require('node:os');
const path = require('node:path');
const fs = require('node:fs');

/* Isolated throwaway DB — must be set before the app is required. */
const dbPath = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'admin-test-')), 'test.db');
process.env.ADMIN_DB_PATH = dbPath;
process.env.ADMIN_USERNAME = 'admin';
process.env.ADMIN_PASSWORD = 'admin123'; // explicit for tests; prod generates/uses env
process.env.JWT_SECRET = 'test-secret';

const { app } = require('../src/server');
const { getDb, runMaintenance } = require('../src/database');
const { startMockCloud, makeDevice: makeCloudDevice } = require('../tools/mock-cloud');
const { syncOnce } = require('../src/fleet-sync');

let server, base, token;

before(async () => {
    await new Promise((resolve) => {
        server = app.listen(0, resolve);
    });
    base = `http://127.0.0.1:${server.address().port}`;

    // login once with the seeded admin account
    const r = await api('POST', '/api/login', { username: 'admin', password: 'admin123' });
    assert.equal(r.status, 200);
    token = r.body.token;
});

after(() => server.close());

async function api(method, url, body, useToken = true) {
    const res = await fetch(base + url, {
        method,
        headers: {
            'Content-Type': 'application/json',
            ...(useToken && token ? { Authorization: `Bearer ${token}` } : {}),
        },
        body: body ? JSON.stringify(body) : undefined,
    });
    let json = null;
    try {
        json = await res.json();
    } catch {
        /* html or empty */
    }
    return { status: res.status, body: json };
}

/* ── Auth ──────────────────────────────────────────────────────────── */

test('login: wrong password rejected', async () => {
    const r = await api('POST', '/api/login', { username: 'admin', password: 'nope' }, false);
    assert.equal(r.status, 401);
});

test('login: unknown user rejected', async () => {
    const r = await api('POST', '/api/login', { username: 'ghost', password: 'x' }, false);
    assert.equal(r.status, 401);
});

test('protected route without token → 401', async () => {
    const res = await fetch(`${base}/api/dashboard`);
    assert.equal(res.status, 401);
});

test('protected route with garbage token → 401', async () => {
    const res = await fetch(`${base}/api/dashboard`, {
        headers: { Authorization: 'Bearer not.a.jwt' },
    });
    assert.equal(res.status, 401);
});

/* ── Customers CRUD ────────────────────────────────────────────────── */

test('customer create → read → update → delete', async () => {
    const created = await api('POST', '/api/customers', {
        email: 'test.cust@example.com',
        name: 'Test Customer',
        plan: 'pro',
    });
    assert.equal(created.status, 200);
    const id = created.body.id;

    const got = await api('GET', `/api/customers/${id}`);
    assert.equal(got.body.name, 'Test Customer');
    assert.equal(got.body.plan, 'pro');

    const upd = await api('PUT', `/api/customers/${id}`, { status: 'suspended' });
    assert.equal(upd.status, 200);
    assert.equal((await api('GET', `/api/customers/${id}`)).body.status, 'suspended');

    assert.equal((await api('DELETE', `/api/customers/${id}`)).status, 200);
    assert.equal((await api('GET', `/api/customers/${id}`)).status, 404);
});

test('customer create requires email + name', async () => {
    const r = await api('POST', '/api/customers', { name: 'No Email' });
    assert.equal(r.status, 400);
});

test('duplicate customer email → 400', async () => {
    await api('POST', '/api/customers', { email: 'dup@example.com', name: 'One' });
    const r = await api('POST', '/api/customers', { email: 'dup@example.com', name: 'Two' });
    assert.equal(r.status, 400);
    assert.match(r.body.error, /already exists/i);
});

test('customer search filter works', async () => {
    await api('POST', '/api/customers', { email: 'findme@example.com', name: 'Findable Fred' });
    const r = await api('GET', '/api/customers?search=Findable');
    assert.ok(r.body.some((c) => c.name === 'Findable Fred'));
});

/* ── Fleet sync (cloud backend → admin panel mirror) ───────────────────
 *
 * The panel used to receive device state directly via POST /heartbeat. It now
 * mirrors it from the cloud backend's read-only /fleet endpoint, so these
 * tests drive a mock cloud rather than a mock ESP32.
 * ─────────────────────────────────────────────────────────────────────── */

test('fleet sync: mirrors devices into the local table', async () => {
    const cloud = await startMockCloud({
        devices: [
            makeCloudDevice(0, {
                uid: 'smartyy-aaa1',
                name: 'Hall Light',
                device_type: 'smart_light',
            }),
            makeCloudDevice(1, {
                uid: 'smartyy-aaa2',
                name: 'Porch Sensor',
                device_type: 'sensor_node',
            }),
        ],
    });

    const result = await syncOnce({ baseUrl: cloud.url, fleetKey: 'dev-fleet-key-change-me' });
    assert.equal(result.ok, true, result.error);
    assert.equal(result.inserted, 2);

    const listed = await api('GET', '/api/devices?search=smartyy-aaa1');
    assert.equal(listed.body.length, 1);
    assert.equal(listed.body[0].name, 'Hall Light');
    assert.equal(listed.body[0].online, 1);
    // Unattached to any installation, and still visible - the LEFT JOIN case.
    assert.equal(listed.body[0].installation_id, null);

    await cloud.close();
});

test('fleet sync: second pass updates rather than duplicating', async () => {
    const cloud = await startMockCloud({
        devices: [makeCloudDevice(0, { uid: 'smartyy-bbb1', name: 'Old Name' })],
    });
    const cfg = { baseUrl: cloud.url, fleetKey: 'dev-fleet-key-change-me' };

    await syncOnce(cfg);
    cloud.setDevices([makeCloudDevice(0, { uid: 'smartyy-bbb1', name: 'New Name' })]);
    const second = await syncOnce(cfg);

    assert.equal(second.inserted, 0);
    assert.equal(second.updated, 1);

    const listed = await api('GET', '/api/devices?search=smartyy-bbb1');
    assert.equal(listed.body.length, 1, 'uid must be unique, not duplicated');
    assert.equal(listed.body[0].name, 'New Name');

    await cloud.close();
});

test('fleet sync: going offline opens one ticket, not one per poll', async () => {
    const cloud = await startMockCloud({
        devices: [makeCloudDevice(0, { uid: 'smartyy-ccc1', name: 'Flaky Sensor', online: true })],
    });
    const cfg = { baseUrl: cloud.url, fleetKey: 'dev-fleet-key-change-me' };

    await syncOnce(cfg); // seen online

    cloud.setDevices([
        makeCloudDevice(0, { uid: 'smartyy-ccc1', name: 'Flaky Sensor', online: false }),
    ]);
    const drop = await syncOnce(cfg);
    assert.equal(drop.tickets, 1, 'the online->offline transition should raise a ticket');

    const tickets = await api('GET', '/api/tickets?search=Flaky');
    assert.ok(tickets.body.length >= 1);
    assert.equal(tickets.body[0].priority, 'high');
    assert.match(tickets.body[0].subject, /Auto:/);

    // Still offline on the next poll: no second ticket while one is open.
    const again = await syncOnce(cfg);
    assert.equal(again.tickets, 0);
    const after = await api('GET', '/api/tickets?search=Flaky');
    assert.equal(after.body.length, tickets.body.length);

    await cloud.close();
});

test('fleet sync: a wrong key fails without throwing', async () => {
    const cloud = await startMockCloud({ devices: [], fleetKey: 'the-real-key' });
    const result = await syncOnce({ baseUrl: cloud.url, fleetKey: 'wrong-key' });
    assert.equal(result.ok, false);
    assert.match(result.error, /401/);
    await cloud.close();
});

test('fleet sync: an unreachable cloud backend does not take the panel down', async () => {
    // Nothing listening on this port.
    const result = await syncOnce({ baseUrl: 'http://127.0.0.1:1', fleetKey: 'k' });
    assert.equal(result.ok, false);
    assert.ok(result.error, 'expected an error message, not a throw');

    // The panel is still serving.
    const health = await api('GET', '/api/dashboard');
    assert.equal(health.status, 200);
});

test('devices endpoint no longer accepts heartbeats', async () => {
    // The route is gone; the SPA catch-all must not resurrect it as a 200.
    const r = await api('POST', '/api/heartbeat', { controller_mac: 'CA:FE:00:00:00:01' });
    assert.notEqual(r.status, 200);
});

/* ── Maintenance (offline detection) ───────────────────────────────── */

test('runMaintenance marks stale installations offline', async () => {
    const cust = await api('POST', '/api/customers', { email: 'stale@example.com', name: 'Stale' });
    const inst = await api('POST', '/api/installations', {
        customer_id: cust.body.id,
        controller_mac: 'CA:FE:00:00:00:03',
    });

    // Backdate past the 10-minute threshold, then run maintenance.
    const db = getDb();
    db.prepare(
        "UPDATE installations SET last_heartbeat=datetime('now','-11 minutes'), online=1 WHERE id=?",
    ).run(inst.body.id);
    runMaintenance();

    const after = await api('GET', `/api/installations/${inst.body.id}`);
    assert.equal(after.body.online, 0);
});

/* ── Tickets ───────────────────────────────────────────────────────── */

test('ticket lifecycle: create → message → resolve', async () => {
    const cust = await api('POST', '/api/customers', {
        email: 'tick@example.com',
        name: 'Ticketer',
    });
    const created = await api('POST', '/api/tickets', {
        customer_id: cust.body.id,
        subject: 'Lamp exploded',
        description: 'boom',
        priority: 'critical',
    });
    const id = created.body.id;

    await api('POST', `/api/tickets/${id}/message`, { message: 'Looking into it' });
    const t = await api('GET', `/api/tickets/${id}`);
    assert.equal(t.body.subject, 'Lamp exploded');
    assert.equal(t.body.messages.length, 1);

    await api('PUT', `/api/tickets/${id}`, { status: 'resolved' });
    const done = await api('GET', `/api/tickets/${id}`);
    assert.equal(done.body.status, 'resolved');
    assert.ok(done.body.resolved_at, 'resolved_at should be stamped');
});

/* ── Dashboard & search ────────────────────────────────────────────── */

test('dashboard aggregates respond with expected shape', async () => {
    const r = await api('GET', '/api/dashboard');
    assert.equal(r.status, 200);
    for (const key of [
        'customers',
        'installations',
        'devices',
        'open_tickets',
        'device_roles',
        'fw_versions',
        'plans',
        'activity',
    ]) {
        assert.ok(key in r.body, `missing dashboard key: ${key}`);
    }
    assert.ok(r.body.customers >= 1);
});

test('global search finds seeded + created entities', async () => {
    const r = await api('GET', '/api/search?q=Ahmed');
    assert.equal(r.status, 200);
    assert.ok(r.body.customers.some((c) => c.name.includes('Ahmed')));
});

test('search with short query returns empty sets', async () => {
    const r = await api('GET', '/api/search?q=a');
    assert.deepEqual(r.body, { customers: [], devices: [], tickets: [] });
});

/* ── Security headers ──────────────────────────────────────────────────────
 *
 * The panel holds customer records and support tickets and shipped with no
 * security headers at all: framable, and with the browser left to guess
 * content types.
 */

test('every response carries the security headers', async () => {
    const res = await fetch(`${base}/api/dashboard`, {
        headers: { Authorization: `Bearer ${token}` },
    });
    assert.equal(res.headers.get('x-content-type-options'), 'nosniff');
    assert.equal(res.headers.get('x-frame-options'), 'DENY');
    assert.equal(res.headers.get('referrer-policy'), 'no-referrer');
    assert.match(res.headers.get('permissions-policy'), /geolocation=\(\)/);

    const csp = res.headers.get('content-security-policy');
    assert.match(csp, /frame-ancestors 'none'/);
    // Scripts get no 'unsafe-inline' escape hatch, unlike styles.
    assert.match(csp, /script-src 'self';/);
});

test('headers are set on unauthenticated responses too', async () => {
    const res = await fetch(`${base}/api/dashboard`);
    assert.equal(res.status, 401);
    assert.equal(res.headers.get('x-content-type-options'), 'nosniff');
});

test('an oversized body is rejected rather than buffered', async () => {
    const res = await fetch(`${base}/api/login`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ username: 'a', password: 'x'.repeat(100 * 1024) }),
    });
    assert.equal(res.status, 413);
});
