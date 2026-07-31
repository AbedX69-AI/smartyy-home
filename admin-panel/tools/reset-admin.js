#!/usr/bin/env node
/**
 * Reset (or create) an admin login.
 *
 * The seeder only runs when `admin_users` is empty, so once the database
 * exists, setting ADMIN_PASSWORD does nothing. If the generated password
 * scrolled past in the console, this is the way back in — short of deleting
 * the database and losing every customer and ticket with it.
 *
 *   node tools/reset-admin.js                     # random password, printed
 *   node tools/reset-admin.js alice               # random, for user "alice"
 *   node tools/reset-admin.js alice 'my-password' # explicit
 */
require('../src/env').loadEnv();

const crypto = require('node:crypto');
const bcrypt = require('bcryptjs');
const { getDb, initDb } = require('../src/database');

const username = process.argv[2] || process.env.ADMIN_USERNAME || 'admin';
const supplied = process.argv[3];
const password = supplied || crypto.randomBytes(12).toString('base64url');

initDb();
const db = getDb();

const existing = db.prepare('SELECT id FROM admin_users WHERE username=?').get(username);
const hash = bcrypt.hashSync(password, 10);

if (existing) {
    db.prepare('UPDATE admin_users SET password=? WHERE id=?').run(hash, existing.id);
    console.log(`Password reset for "${username}".`);
} else {
    db.prepare(
        'INSERT INTO admin_users (username,password,role,name,avatar_color) VALUES (?,?,?,?,?)',
    ).run(username, hash, 'owner', username, '#4f8cff');
    console.log(`Created admin "${username}".`);
}

if (!supplied) {
    console.log(`\n  username: ${username}`);
    console.log(`  password: ${password}\n`);
    console.log('Save it now — it is not stored anywhere in plaintext.');
}
