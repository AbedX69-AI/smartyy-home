/**
 * .env loading.
 *
 * This is the bug that made the admin panel unloggable-into: the README told
 * you to create a .env, and nothing read it. Worth its own tests because the
 * failure was completely silent.
 */
const { test } = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');

const { loadEnv } = require('../src/env');

function writeEnv(contents) {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'env-test-'));
    const file = path.join(dir, '.env');
    fs.writeFileSync(file, contents);
    return file;
}

function clean(...keys) {
    for (const k of keys) delete process.env[k];
}

test('a missing file is not an error', () => {
    assert.deepEqual(loadEnv('/nonexistent/.env'), []);
});

test('simple assignments are applied', () => {
    clean('T_ONE', 'T_TWO');
    const file = writeEnv('T_ONE=hello\nT_TWO=world\n');
    const applied = loadEnv(file);
    assert.deepEqual(applied.sort(), ['T_ONE', 'T_TWO']);
    assert.equal(process.env.T_ONE, 'hello');
    assert.equal(process.env.T_TWO, 'world');
    clean('T_ONE', 'T_TWO');
});

test('comments and blank lines are skipped', () => {
    clean('T_REAL');
    const file = writeEnv('# a comment\n\n   \nT_REAL=yes\n# trailing\n');
    assert.deepEqual(loadEnv(file), ['T_REAL']);
    assert.equal(process.env.T_REAL, 'yes');
    clean('T_REAL');
});

test('the real environment always wins', () => {
    // A stale .env in the working directory must never override what systemd,
    // Docker or a secret manager set.
    process.env.T_PRESET = 'from-environment';
    const file = writeEnv('T_PRESET=from-file\n');
    assert.deepEqual(loadEnv(file), []);
    assert.equal(process.env.T_PRESET, 'from-environment');
    clean('T_PRESET');
});

test('surrounding quotes are stripped', () => {
    clean('T_DQ', 'T_SQ');
    const file = writeEnv('T_DQ="two words"\nT_SQ=\'other words\'\n');
    loadEnv(file);
    assert.equal(process.env.T_DQ, 'two words');
    assert.equal(process.env.T_SQ, 'other words');
    clean('T_DQ', 'T_SQ');
});

test('an export prefix is tolerated', () => {
    clean('T_EXPORTED');
    const file = writeEnv('export T_EXPORTED=fine\n');
    loadEnv(file);
    assert.equal(process.env.T_EXPORTED, 'fine');
    clean('T_EXPORTED');
});

test('a value containing = survives', () => {
    clean('T_B64');
    const file = writeEnv('T_B64=abc==\n');
    loadEnv(file);
    assert.equal(process.env.T_B64, 'abc==');
    clean('T_B64');
});

test('an empty value is respected, not skipped', () => {
    // ALLOWED_ORIGINS= is meaningful: it means "unset", not "missing".
    clean('T_EMPTY');
    const file = writeEnv('T_EMPTY=\n');
    assert.deepEqual(loadEnv(file), ['T_EMPTY']);
    assert.equal(process.env.T_EMPTY, '');
    clean('T_EMPTY');
});

test('a line with no = is ignored rather than throwing', () => {
    const file = writeEnv('THIS_IS_NOT_AN_ASSIGNMENT\nT_OK=1\n');
    clean('T_OK');
    assert.deepEqual(loadEnv(file), ['T_OK']);
    clean('T_OK');
});
