/**
 * Role checks for the ops panel.
 *
 * Deliberately free of express, jsonwebtoken and better-sqlite3 so it runs
 * anywhere. better-sqlite3 needs a native build that does not work in every
 * environment this repo gets worked on in, which is why the route-level suite
 * is CI-only — and a rule about who may delete a customer should not be
 * something you need a compiler to check.
 */
const test = require('node:test');
const assert = require('node:assert');

const { can, requireCan, PRIVILEGED } = require('../src/roles');

/* ── The rule itself ────────────────────────────────────────────────── */

test('an owner may delete a customer', () => {
    assert.strictEqual(can('owner', 'customer:delete'), true);
});

test('support may not delete a customer', () => {
    // The whole point. Deleting a customer cascades to their installations,
    // devices and tickets, and there is no undo in the UI.
    assert.strictEqual(can('support', 'customer:delete'), false);
});

test('an unknown role may not delete a customer', () => {
    assert.strictEqual(can('viewer', 'customer:delete'), false);
    assert.strictEqual(can('', 'customer:delete'), false);
    assert.strictEqual(can(undefined, 'customer:delete'), false);
});

test('an unknown action is refused, not allowed', () => {
    // A typo in a route name should lock the door rather than open it.
    assert.strictEqual(can('owner', 'customer:destroy'), false);
    assert.strictEqual(can('owner', ''), false);
});

test('every privileged action names at least one role', () => {
    for (const [action, roles] of Object.entries(PRIVILEGED)) {
        assert.ok(Array.isArray(roles), `${action} must map to an array`);
        assert.ok(roles.length > 0, `${action} would be impossible for everyone`);
    }
});

/* ── The middleware ─────────────────────────────────────────────────── */

function fakeRes() {
    return {
        code: 0,
        body: null,
        status(c) {
            this.code = c;
            return this;
        },
        json(b) {
            this.body = b;
            return this;
        },
    };
}

test('the middleware lets a permitted role through', () => {
    const res = fakeRes();
    let called = false;
    requireCan('customer:delete')({ user: { role: 'owner' } }, res, () => {
        called = true;
    });
    assert.strictEqual(called, true);
    assert.strictEqual(res.code, 0);
});

test('the middleware refuses a role without the privilege', () => {
    const res = fakeRes();
    let called = false;
    requireCan('customer:delete')({ user: { role: 'support' } }, res, () => {
        called = true;
    });
    assert.strictEqual(called, false);
    assert.strictEqual(res.code, 403);
});

test('the middleware refuses when there is no user at all', () => {
    // It sits behind `auth`, but a missing token must not read as a missing
    // restriction if the two are ever mounted in the wrong order.
    const res = fakeRes();
    let called = false;
    requireCan('customer:delete')({}, res, () => {
        called = true;
    });
    assert.strictEqual(called, false);
    assert.strictEqual(res.code, 403);
});

test('the middleware refuses a user with no role field', () => {
    const res = fakeRes();
    let called = false;
    requireCan('customer:delete')({ user: { id: 1 } }, res, () => {
        called = true;
    });
    assert.strictEqual(called, false);
    assert.strictEqual(res.code, 403);
});
