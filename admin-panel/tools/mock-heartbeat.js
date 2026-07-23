#!/usr/bin/env node
/**
 * Mock ESP32 controller — simulates the firmware's heartbeat POST to the
 * admin panel (`POST /api/heartbeat`), since there's no real hardware here.
 *
 * Used three ways:
 *   1. Imported by the test suite (payload builder + sender).
 *   2. Run standalone against a dev server:
 *        node tools/mock-heartbeat.js --url http://localhost:3000 --mac AA:BB:CC:DD:EE:01 --interval 5
 *   3. Driven by the load test to generate realistic device traffic.
 *
 * Payload shape mirrors what devices/controller's web_api/heartbeat client
 * would send: controller identity + a device roster with fw/error stats.
 */

const DEVICE_ROLES = ['controller', 'light', 'garage', 'socket', 'sensor', 'room_ctrl'];
const BOARDS = ['ESP32-S3', 'ESP32-C6', 'ESP32-WROOM'];

/** Build one device entry for the roster. */
function makeDevice(i, opts = {}) {
    return {
        mac: opts.mac || `DE:AD:BE:EF:${String(i).padStart(2, '0')}:01`,
        name: opts.name || `${DEVICE_ROLES[i % DEVICE_ROLES.length]} ${i}`,
        role: opts.role || DEVICE_ROLES[i % DEVICE_ROLES.length],
        fw_major: opts.fw_major ?? 2,
        fw_minor: opts.fw_minor ?? 0,
        board_type: opts.board_type || BOARDS[i % BOARDS.length],
        error_count: opts.error_count ?? 0,
    };
}

/** Build a full heartbeat payload for one controller. */
function makeHeartbeat(opts = {}) {
    const deviceCount = opts.deviceCount ?? 3;
    return {
        controller_mac: opts.controller_mac || 'AA:BB:CC:DD:EE:99',
        ip: opts.ip || '192.168.1.123',
        fw_version: opts.fw_version || '2.0.0',
        wifi_ssid: opts.wifi_ssid || 'TestNet',
        devices: opts.devices || Array.from({ length: deviceCount }, (_, i) => makeDevice(i, opts.deviceOpts || {})),
    };
}

/** POST a heartbeat to a running admin panel. Returns {status, body}. */
async function sendHeartbeat(baseUrl, payload) {
    const res = await fetch(`${baseUrl}/api/heartbeat`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(payload),
    });
    let body = null;
    try { body = await res.json(); } catch { /* non-JSON error page */ }
    return { status: res.status, body };
}

module.exports = { makeDevice, makeHeartbeat, sendHeartbeat };

/* ── CLI mode ─────────────────────────────────────────────────────────── */
if (require.main === module) {
    const args = process.argv.slice(2);
    const get = (flag, dflt) => {
        const i = args.indexOf(flag);
        return i >= 0 ? args[i + 1] : dflt;
    };
    const url = get('--url', 'http://localhost:3000');
    const mac = get('--mac', 'AA:BB:CC:DD:EE:01');
    const intervalSec = Number(get('--interval', '10'));
    const devices = Number(get('--devices', '4'));

    console.log(`Mock controller ${mac} → ${url} every ${intervalSec}s (${devices} devices)`);
    const tick = async () => {
        const payload = makeHeartbeat({ controller_mac: mac, deviceCount: devices });
        try {
            const { status, body } = await sendHeartbeat(url, payload);
            console.log(`[${new Date().toISOString()}] heartbeat → ${status}`, body);
        } catch (e) {
            console.error('heartbeat failed:', e.message);
        }
    };
    tick();
    setInterval(tick, intervalSec * 1000);
}
