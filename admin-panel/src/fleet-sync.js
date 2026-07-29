/**
 * Fleet sync — mirrors device state from the cloud backend into the ops DB.
 *
 * WHY THIS REPLACED `POST /heartbeat`
 * -----------------------------------
 * The admin panel used to expose its own heartbeat endpoint that ESP32
 * controllers posted to directly. That made it a second device API with a
 * second device table, fed independently of the cloud backend, and the two
 * could disagree about whether a device was online, what firmware it ran, or
 * whether it existed at all.
 *
 * The cloud backend is now the only thing devices talk to. This module polls
 * its read-only `/fleet` endpoint and folds the result into the local
 * `devices` table, which exists purely so support tickets can reference
 * hardware and the dashboard can join device state against customer records
 * without a network hop per row.
 *
 * DIRECTION OF TRUTH
 * ------------------
 *   cloud backend  ->  admin panel        device identity, firmware, liveness
 *   admin panel    ->  (nowhere)          customers, installations, tickets
 *
 * The mirror is disposable. Deleting every row here loses nothing that cannot
 * be refetched on the next poll; only the ops-owned tables carry unique data.
 */
'use strict';

const { getDb } = require('./database');

const DEFAULT_INTERVAL_MS = 60_000;

/** Resolve config from the environment, with dev-friendly defaults. */
function config() {
    return {
        baseUrl: (process.env.SMARTYY_CLOUD_URL || 'http://localhost:8000').replace(/\/+$/, ''),
        fleetKey: process.env.SMARTYY_FLEET_KEY || 'dev-fleet-key-change-me',
        intervalMs: Number(process.env.SMARTYY_FLEET_POLL_MS || DEFAULT_INTERVAL_MS),
    };
}

/**
 * Fetch one page of fleet state from the cloud backend.
 *
 * @returns {Promise<{summary: object, devices: object[]}>}
 * @throws  {Error} on transport failure or a non-2xx response.
 */
async function fetchFleet({ baseUrl, fleetKey }) {
    const res = await fetch(`${baseUrl}/fleet?limit=2000`, {
        headers: { 'X-Fleet-Key': fleetKey },
        // Ops polling must never wedge the panel; give up and retry next tick.
        signal: AbortSignal.timeout(10_000),
    });
    if (!res.ok) {
        throw new Error(`fleet fetch failed: ${res.status} ${res.statusText}`);
    }
    return res.json();
}

/**
 * Fold a fleet snapshot into the local mirror.
 *
 * Devices are matched to an installation by uid prefix registration; a device
 * the panel has never seen is inserted unattached, so support can still find
 * it by uid before anyone has linked it to a customer.
 *
 * @param {object[]} devices  Rows from the cloud `/fleet` response.
 * @returns {{inserted: number, updated: number, tickets: number}}
 */
function applyFleet(devices) {
    const db = getDb();
    const now = new Date().toISOString();
    let inserted = 0;
    let updated = 0;
    let tickets = 0;

    const findByUid = db.prepare('SELECT id, online, fw_version FROM devices WHERE uid = ?');
    const insert = db.prepare(`
        INSERT INTO devices (uid, name, role, fw_version, online, last_seen, installation_id)
        VALUES (?, ?, ?, ?, ?, ?, NULL)`);
    const update = db.prepare(`
        UPDATE devices SET name = ?, role = ?, fw_version = ?, online = ?, last_seen = ?
        WHERE id = ?`);

    const tx = db.transaction(() => {
        for (const d of devices) {
            const existing = findByUid.get(d.uid);
            const lastSeen = d.last_seen || now;
            const online = d.online ? 1 : 0;

            if (!existing) {
                insert.run(d.uid, d.name, d.device_type, d.fw_version, online, lastSeen);
                inserted += 1;
                continue;
            }

            update.run(d.name, d.device_type, d.fw_version, online, lastSeen, existing.id);
            updated += 1;

            // Raise a ticket the first time a device drops offline, so support
            // hears about it without anyone watching the dashboard. Only on the
            // transition — a device that stays down must not generate a ticket
            // every minute.
            if (existing.online === 1 && online === 0) {
                tickets += openOutageTicket(db, existing.id, d);
            }
        }
    });
    tx();

    return { inserted, updated, tickets };
}

/**
 * Open an outage ticket for a device that just went offline.
 *
 * @returns {number} 1 if a ticket was created, 0 if one was already open.
 */
function openOutageTicket(db, deviceId, device) {
    const open = db
        .prepare(
            "SELECT id FROM support_tickets WHERE device_id = ? AND status IN ('open','in_progress')",
        )
        .get(deviceId);
    if (open) {
        return 0;
    }

    const row = db.prepare('SELECT installation_id FROM devices WHERE id = ?').get(deviceId);
    const installationId = row ? row.installation_id : null;
    const customerId = installationId
        ? (
              db
                  .prepare('SELECT customer_id FROM installations WHERE id = ?')
                  .get(installationId) || {}
          ).customer_id
        : null;

    db.prepare(
        `
        INSERT INTO support_tickets (customer_id, installation_id, device_id, subject, description, priority)
        VALUES (?, ?, ?, ?, ?, ?)`,
    ).run(
        customerId ?? null,
        installationId ?? null,
        deviceId,
        `Auto: ${device.name || device.uid} went offline`,
        `Device ${device.uid} (${device.device_type}) stopped reporting to the cloud backend.`,
        'high',
    );
    return 1;
}

/**
 * Run a single sync pass.
 *
 * Errors are caught and reported rather than thrown: a cloud backend that is
 * briefly unreachable must not take the ops panel down with it, and the next
 * tick will pick up whatever was missed.
 *
 * @returns {Promise<{ok: boolean, error?: string, inserted?: number, updated?: number, tickets?: number}>}
 */
async function syncOnce(cfg = config()) {
    try {
        const payload = await fetchFleet(cfg);
        const stats = applyFleet(payload.devices || []);
        return { ok: true, ...stats, summary: payload.summary };
    } catch (err) {
        return { ok: false, error: err.message };
    }
}

/**
 * Start polling. Returns a stop function.
 *
 * @param {object} [cfg]
 * @returns {() => void}
 */
function startFleetSync(cfg = config()) {
    let stopped = false;

    const tick = async () => {
        if (stopped) return;
        const result = await syncOnce(cfg);
        if (!result.ok) {
            console.warn(`[fleet-sync] ${result.error}`);
        } else if (result.inserted || result.tickets) {
            console.log(
                `[fleet-sync] +${result.inserted} new, ${result.updated} updated, ${result.tickets} tickets`,
            );
        }
    };

    tick();
    const handle = setInterval(tick, cfg.intervalMs);
    // Do not hold the process open purely to poll.
    if (typeof handle.unref === 'function') handle.unref();

    return () => {
        stopped = true;
        clearInterval(handle);
    };
}

module.exports = { startFleetSync, syncOnce, applyFleet, config };
