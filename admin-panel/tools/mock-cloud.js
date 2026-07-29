#!/usr/bin/env node
/**
 * Mock cloud backend — serves the `/fleet` endpoint the admin panel mirrors.
 *
 * Replaces tools/mock-heartbeat.js, which simulated ESP32 controllers posting
 * to this panel's old `POST /heartbeat`. That endpoint is gone: devices talk
 * only to the cloud backend now, so what needs faking is the *cloud*, not the
 * hardware.
 *
 * Used three ways:
 *   1. Imported by the test suite (fleet builder + a real HTTP server).
 *   2. Run standalone against a dev panel:
 *        node tools/mock-cloud.js --port 8000 --devices 12
 *   3. Driven by the load test to generate realistic fleet churn.
 *
 * The response shape mirrors cloud-backend/app/routers/fleet.py exactly. If
 * that contract changes, this file is the second place to update, and the
 * admin panel's tests will fail loudly until it is.
 */
'use strict';

const http = require('node:http');

const DEVICE_TYPES = [
    'controller',
    'smart_light',
    'garage_door',
    'smart_socket',
    'sensor_node',
    'room_controller',
];

/**
 * Build one device row as the cloud `/fleet` endpoint would return it.
 *
 * @param {number} i     Index, used to derive a stable uid.
 * @param {object} opts  Field overrides.
 */
function makeDevice(i, opts = {}) {
    const type = opts.device_type || DEVICE_TYPES[i % DEVICE_TYPES.length];
    return {
        uid: opts.uid || `smartyy-mock${String(i).padStart(4, '0')}`,
        device_type: type,
        name: opts.name || `${type} ${i}`,
        room: opts.room ?? '',
        fw_version: opts.fw_version || '2.0.0',
        hw_revision: opts.hw_revision || 'A',
        online: opts.online ?? true,
        last_seen: opts.last_seen || new Date().toISOString(),
        claimed: opts.claimed ?? true,
        owner_email: opts.owner_email ?? 'owner@example.com',
        created_at: opts.created_at || new Date().toISOString(),
    };
}

/**
 * Build a full `/fleet` response body.
 *
 * @param {object[]} devices
 */
function makeFleet(devices) {
    return {
        summary: {
            total: devices.length,
            online: devices.filter((d) => d.online).length,
            offline: devices.filter((d) => !d.online).length,
            unclaimed: devices.filter((d) => !d.claimed).length,
        },
        devices,
    };
}

/**
 * Start a mock cloud backend.
 *
 * The returned handle exposes `setDevices()` so a test can change what the
 * fleet looks like between sync passes — which is how the offline-transition
 * and ticket-dedup behaviour gets exercised.
 *
 * @param {object}   [opts]
 * @param {object[]} [opts.devices]  Initial fleet.
 * @param {string}   [opts.fleetKey] Expected X-Fleet-Key value.
 * @param {number}   [opts.port]     0 picks a free port.
 * @returns {Promise<{url: string, port: number, setDevices: Function, requests: () => number, close: Function}>}
 */
function startMockCloud(opts = {}) {
    let devices = opts.devices || [];
    const fleetKey = opts.fleetKey || 'dev-fleet-key-change-me';
    let requestCount = 0;

    const server = http.createServer((req, res) => {
        const url = new URL(req.url, 'http://localhost');

        if (!url.pathname.startsWith('/fleet')) {
            res.writeHead(404, { 'Content-Type': 'application/json' });
            res.end(JSON.stringify({ detail: 'Not Found' }));
            return;
        }

        // Mirror the real service's auth so a test that forgets the key sees
        // the same 401 a misconfigured deployment would.
        if (req.headers['x-fleet-key'] !== fleetKey) {
            res.writeHead(401, { 'Content-Type': 'application/json' });
            res.end(JSON.stringify({ detail: 'Invalid fleet key' }));
            return;
        }

        requestCount += 1;
        res.writeHead(200, { 'Content-Type': 'application/json' });
        res.end(JSON.stringify(makeFleet(devices)));
    });

    return new Promise((resolve) => {
        server.listen(opts.port || 0, () => {
            const { port } = server.address();
            resolve({
                url: `http://127.0.0.1:${port}`,
                port,
                setDevices: (next) => {
                    devices = next;
                },
                requests: () => requestCount,
                close: () => new Promise((done) => server.close(done)),
            });
        });
    });
}

/* ── CLI ──────────────────────────────────────────────────────────────── */

if (require.main === module) {
    const args = process.argv.slice(2);
    const arg = (name, fallback) => {
        const i = args.indexOf(`--${name}`);
        return i >= 0 ? args[i + 1] : fallback;
    };

    const count = Number(arg('devices', 8));
    const port = Number(arg('port', 8000));
    const fleet = Array.from({ length: count }, (_, i) => makeDevice(i));

    startMockCloud({ devices: fleet, port }).then((mock) => {
        console.log(`mock cloud backend on ${mock.url}/fleet  (${count} devices)`);
        console.log('point the panel at it with:');
        console.log(`  SMARTYY_CLOUD_URL=${mock.url} npm start`);
    });
}

module.exports = { makeDevice, makeFleet, startMockCloud, DEVICE_TYPES };
