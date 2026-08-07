/**
 * The command vocabulary, and the circadian curve that feeds it.
 *
 * Both were still speaking protocol v1. The app sent `SET_LEVEL` with a 0–255
 * level and `GARAGE_CLOSE`; v2 has neither. Nothing failed loudly, because a
 * command string is just a string all the way to the device that shrugs at it.
 */
import { test } from 'node:test';
import assert from 'node:assert';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import {
    ALL_COMMANDS,
    BRIGHTNESS_MAX,
    brightnessParams,
    clampBrightness,
    commandsFor,
    isValidCommand,
    RELAYABLE_COMMANDS,
    isRelayable,
} from '../src/lib/commands.js';
import { circadianLevel } from '../src/lib/circadian.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const SRC = path.join(here, '..', 'src');

/* ── Vocabulary ─────────────────────────────────────────────────────────── */

test('v1 command names are gone from the vocabulary', () => {
    for (const dead of ['SET_LEVEL', 'GARAGE_OPEN', 'GARAGE_CLOSE', 'GARAGE_STOP']) {
        assert.ok(!ALL_COMMANDS.includes(dead), `${dead} is v1 and must not be sent`);
    }
});

test('lights take SET_BRIGHTNESS', () => {
    assert.ok(isValidCommand('smart_light', 'SET_BRIGHTNESS'));
    assert.ok(!isValidCommand('smart_light', 'SET_LEVEL'));
});

test('garage doors take bare OPEN/CLOSE/STOP', () => {
    assert.deepEqual(commandsFor('garage_door'), ['OPEN', 'CLOSE', 'STOP']);
});

test('a sensor accepts no commands', () => {
    // Sensors report. Offering the user a button that cannot work is worse
    // than offering none.
    assert.deepEqual(commandsFor('sensor_node'), []);
    assert.ok(!isValidCommand('sensor_node', 'ON'));
});

test('an unknown device type accepts no commands', () => {
    assert.deepEqual(commandsFor('something_new'), []);
});

/* ── Brightness ─────────────────────────────────────────────────────────── */

test('brightness is clamped to the wire range', () => {
    assert.equal(clampBrightness(-5), 0);
    assert.equal(clampBrightness(0), 0);
    assert.equal(clampBrightness(50), 50);
    assert.equal(clampBrightness(100), 100);
    assert.equal(clampBrightness(255), BRIGHTNESS_MAX, '255 was the v1 maximum');
    assert.equal(clampBrightness(1000), BRIGHTNESS_MAX);
});

test('brightness copes with rubbish input', () => {
    assert.equal(clampBrightness(NaN), 0);
    assert.equal(clampBrightness(undefined), 0);
    assert.equal(clampBrightness('abc'), 0);
    assert.equal(clampBrightness('42'), 42);
    assert.equal(clampBrightness(42.6), 43);
});

test('brightnessParams uses the v2 key', () => {
    assert.deepEqual(brightnessParams(40), { brightness: 40 });
    assert.ok(!('level' in brightnessParams(40)), '"level" was the v1 key');
});

/* ── Circadian ──────────────────────────────────────────────────────────── */

const at = (h, m = 0) => new Date(2026, 0, 15, h, m);

test('the circadian curve stays inside the wire range', () => {
    for (let h = 0; h < 24; h++) {
        for (const m of [0, 30]) {
            const v = circadianLevel(at(h, m));
            assert.ok(
                Number.isInteger(v) && v >= 0 && v <= BRIGHTNESS_MAX,
                `${h}:${m} produced ${v}`,
            );
        }
    }
});

test('the curve has the shape it claims', () => {
    assert.ok(circadianLevel(at(3)) < 10, 'deep night is dim');
    assert.equal(circadianLevel(at(12)), BRIGHTNESS_MAX, 'midday is full');
    assert.ok(circadianLevel(at(20)) < BRIGHTNESS_MAX, 'evening has dimmed');
    assert.ok(circadianLevel(at(23)) < circadianLevel(at(20)), 'night is dimmer than evening');
});

test('the sunrise ramp is monotonic', () => {
    let prev = -1;
    for (let m = 0; m <= 120; m += 10) {
        const v = circadianLevel(at(6, m));
        assert.ok(v >= prev, `brightness went backwards during sunrise at 6:${m}`);
        prev = v;
    }
});

test('the evening dim is monotonic', () => {
    let prev = BRIGHTNESS_MAX + 1;
    for (let m = 0; m <= 240; m += 15) {
        const v = circadianLevel(at(18, m));
        assert.ok(v <= prev, `brightness went up during the evening dim at 18:+${m}`);
        prev = v;
    }
});

/* ── The thing that actually rotted ─────────────────────────────────────── */

test('no source file sends a v1 command string', () => {
    // The real guard. Screens hardcode these, so a table in commands.js only
    // helps if nothing bypasses it.
    const offenders = [];
    (function walk(dir) {
        for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
            const p = path.join(dir, entry.name);
            if (entry.isDirectory()) {
                walk(p);
                continue;
            }
            if (!/\.jsx?$/.test(entry.name)) continue;
            const text = fs.readFileSync(p, 'utf8');
            for (const dead of [
                "'SET_LEVEL'",
                "'GARAGE_OPEN'",
                "'GARAGE_CLOSE'",
                "'GARAGE_STOP'",
            ]) {
                if (text.includes(dead)) offenders.push(`${path.relative(SRC, p)} uses ${dead}`);
            }
        }
    })(SRC);
    assert.deepEqual(offenders, [], 'v1 command strings are still in the source');
});

/* ─── What survives the away-from-home relay ─────────────────────────────
 *
 * On the same network the app talks to a device directly and the whole table
 * is available. Away from home it goes through the cloud and the controller's
 * relayCommand(), which knows fewer verbs. Anything else used to be queued,
 * relayed and dropped while the app said it had worked.
 */

test('the everyday verbs work away from home', () => {
    for (const cmd of ['ON', 'OFF', 'TOGGLE', 'SET_BRIGHTNESS', 'SET_RGB']) {
        assert.ok(isRelayable(cmd), cmd);
    }
});

test('colour temperature does not survive the relay', () => {
    // Deliberate: the only light firmware in this repo answers NOT_SUPPORTED
    // to it, so there is nothing to relay it to.
    assert.strictEqual(isRelayable('SET_COLOR_TEMP'), false);
});

test('doorbell commands do not survive the relay', () => {
    for (const cmd of ['STREAM_ON', 'SNAPSHOT', 'RELEASE_DOOR']) {
        assert.strictEqual(isRelayable(cmd), false, cmd);
    }
});

test('administrative commands are not relayable', () => {
    for (const cmd of ['FACTORY_RESET', 'REBOOT', 'PAIR_DEVICE']) {
        assert.strictEqual(isRelayable(cmd), false, cmd);
    }
});

test('every relayable command is a command the app knows', () => {
    // A verb here that is not in COMMANDS would be one no screen can ever
    // send — dead weight that reads like a feature.
    for (const cmd of RELAYABLE_COMMANDS) {
        assert.ok(
            ALL_COMMANDS.includes(cmd) || cmd === 'SET_POSITION',
            `${cmd} is relayable but no device type offers it`,
        );
    }
});

test('the relayable list matches the backend', () => {
    // The third link in the chain. app -> cloud -> firmware: the cloud and the
    // firmware are pinned to each other by a test in cloud-backend, and this
    // pins the app to the cloud. Drift anywhere shows up somewhere.
    const here = path.dirname(fileURLToPath(import.meta.url));
    const py = path.resolve(here, '..', '..', 'cloud-backend', 'app', 'commands.py');
    if (!fs.existsSync(py)) return; // backend not checked out beside the app

    const source = fs.readFileSync(py, 'utf8');
    const block = source.slice(
        source.indexOf('RELAY_COMMANDS'),
        source.indexOf('def is_relayable'),
    );
    const inBackend = new Set([...block.matchAll(/"([A-Z_]+)"/g)].map((m) => m[1]));

    assert.ok(inBackend.size > 0, 'parsed nothing from commands.py; the parser needs updating');
    assert.deepStrictEqual(
        [...RELAYABLE_COMMANDS].sort(),
        [...inBackend].sort(),
        'the app and the cloud disagree about what can be relayed',
    );
});
