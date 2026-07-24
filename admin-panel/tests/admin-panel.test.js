/**
 * Admin panel API tests — node:test, zero extra dependencies.
 *
 * The ESP32 heartbeat endpoint is exercised through the mock heartbeat
 * sender (tools/mock-heartbeat.js) — no real hardware needed.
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
process.env.ADMIN_PASSWORD = 'admin123';     // explicit for tests; prod generates/uses env
process.env.JWT_SECRET = 'test-secret';

const { app } = require('../src/server');
const { getDb, runMaintenance } = require('../src/database');
const { makeHeartbeat, makeDevice, sendHeartbeat } = require('../tools/mock-heartbeat');

let server, base, token;

before(async () => {
    await new Promise((resolve) => { server = app.listen(0, resolve); });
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
    try { json = await res.json(); } catch { /* html or empty */ }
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
    const created = await api('POST', '/api/customers',
        { email: 'test.cust@example.com', name: 'Test Customer', plan: 'pro' });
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
    assert.ok(r.body.some(c => c.name === 'Findable Fred'));
});

/* ── Heartbeat (mock ESP32 → admin panel) ──────────────────────────── */

test('heartbeat: unknown controller MAC → 404', async () => {
    const { status } = await sendHeartbeat(base, makeHeartbeat({ controller_mac: 'FF:FF:FF:00:00:00' }));
    assert.equal(status, 404);
});

test('heartbeat: missing controller_mac → 400', async () => {
    const { status } = await sendHeartbeat(base, { ip: '1.2.3.4' });
    assert.equal(status, 400);
});

test('heartbeat: full flow — registers devices, marks online, upserts', async () => {
    // register a customer + installation the controller belongs to
    const cust = await api('POST', '/api/customers', { email: 'hb@example.com', name: 'HB Owner' });
    const inst = await api('POST', '/api/installations',
        { customer_id: cust.body.id, name: 'HB Home', controller_mac: 'CA:FE:00:00:00:01' });
    assert.equal(inst.status, 200);

    // mock controller phones home with 3 devices
    const hb = makeHeartbeat({
        controller_mac: 'CA:FE:00:00:00:01',
        ip: '10.1.2.3',
        fw_version: '2.1.0',
        deviceCount: 3,
    });
    const first = await sendHeartbeat(base, hb);
    assert.equal(first.status, 200);
    assert.equal(first.body.ok, true);

    // installation is online with correct metadata
    const instAfter = await api('GET', `/api/installations/${inst.body.id}`);
    assert.equal(instAfter.body.online, 1);
    assert.equal(instAfter.body.controller_ip, '10.1.2.3');
    assert.equal(instAfter.body.fw_version, '2.1.0');
    assert.equal(instAfter.body.device_count, 3);
    assert.equal(instAfter.body.devices.length, 3);
    assert.ok(instAfter.body.devices.every(d => d.online === 1));

    // second heartbeat with a renamed device → upsert, not duplicate
    hb.devices[0].name = 'Renamed Light';
    await sendHeartbeat(base, hb);
    const after2 = await api('GET', `/api/installations/${inst.body.id}`);
    assert.equal(after2.body.devices.length, 3);
    assert.ok(after2.body.devices.some(d => d.name === 'Renamed Light'));
});

test('heartbeat: rising error_count auto-creates a high-priority ticket', async () => {
    const cust = await api('POST', '/api/customers', { email: 'err@example.com', name: 'Err Owner' });
    const inst = await api('POST', '/api/installations',
        { customer_id: cust.body.id, name: 'Err Home', controller_mac: 'CA:FE:00:00:00:02' });

    const dev = makeDevice(0, { mac: 'ER:RO:RD:EV:00:01', name: 'Flaky Sensor', role: 'sensor' });

    // first heartbeat: no errors
    await sendHeartbeat(base, makeHeartbeat({ controller_mac: 'CA:FE:00:00:00:02', devices: [dev] }));
    // second heartbeat: errors appeared
    dev.error_count = 5;
    await sendHeartbeat(base, makeHeartbeat({ controller_mac: 'CA:FE:00:00:00:02', devices: [dev] }));

    const tickets = await api('GET', '/api/tickets?search=Flaky');
    assert.ok(tickets.body.length >= 1, 'expected an auto-created ticket');
    const t = tickets.body[0];
    assert.equal(t.priority, 'high');
    assert.match(t.subject, /Auto:/);

    // third heartbeat with same errors → no duplicate ticket while one is open
    await sendHeartbeat(base, makeHeartbeat({ controller_mac: 'CA:FE:00:00:00:02', devices: [dev] }));
    const again = await api('GET', '/api/tickets?search=Flaky');
    assert.equal(again.body.length, tickets.body.length);
});

/* ── Maintenance (offline detection) ───────────────────────────────── */

test('runMaintenance marks stale installations/devices offline', async () => {
    const cust = await api('POST', '/api/customers', { email: 'stale@example.com', name: 'Stale' });
    const inst = await api('POST', '/api/installations',
        { customer_id: cust.body.id, controller_mac: 'CA:FE:00:00:00:03' });
    await sendHeartbeat(base, makeHeartbeat({ controller_mac: 'CA:FE:00:00:00:03', deviceCount: 1 }));

    // backdate the heartbeat past the 10-minute threshold, then run maintenance
    const db = getDb();
    db.prepare("UPDATE installations SET last_heartbeat=datetime('now','-11 minutes') WHERE id=?")
      .run(inst.body.id);
    db.prepare("UPDATE devices SET last_seen=datetime('now','-11 minutes') WHERE installation_id=?")
      .run(inst.body.id);
    runMaintenance();

    const after = await api('GET', `/api/installations/${inst.body.id}`);
    assert.equal(after.body.online, 0);
    assert.ok(after.body.devices.every(d => d.online === 0));
});

/* ── Tickets ───────────────────────────────────────────────────────── */

test('ticket lifecycle: create → message → resolve', async () => {
    const cust = await api('POST', '/api/customers', { email: 'tick@example.com', name: 'Ticketer' });
    const created = await api('POST', '/api/tickets',
        { customer_id: cust.body.id, subject: 'Lamp exploded', description: 'boom', priority: 'critical' });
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
    for (const key of ['customers', 'installations', 'devices', 'open_tickets',
                       'device_roles', 'fw_versions', 'plans', 'activity']) {
        assert.ok(key in r.body, `missing dashboard key: ${key}`);
    }
    assert.ok(r.body.customers >= 1);
});

test('global search finds seeded + created entities', async () => {
    const r = await api('GET', '/api/search?q=Ahmed');
    assert.equal(r.status, 200);
    assert.ok(r.body.customers.some(c => c.name.includes('Ahmed')));
});

test('search with short query returns empty sets', async () => {
    const r = await api('GET', '/api/search?q=a');
    assert.deepEqual(r.body, { customers: [], devices: [], tickets: [] });
});
