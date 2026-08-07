const express = require('express');
const bcrypt = require('bcryptjs');
const jwt = require('jsonwebtoken');
const rateLimit = require('express-rate-limit');
const { getDb } = require('./database');
const crypto = require('node:crypto');
const { requireCan } = require('./roles');

const router = express.Router();

/* JWT secret must be provided via env in production. In dev we fall back to a
 * clearly-insecure value; in production a missing secret is a hard error so we
 * never sign tokens with a known/guessable key. */
const JWT_SECRET =
    process.env.JWT_SECRET ||
    (process.env.NODE_ENV === 'production' ? null : 'dev-only-insecure-secret');
if (!JWT_SECRET) {
    throw new Error(
        'JWT_SECRET must be set in production (refusing to start with a default secret).',
    );
}

/*
 * Something valid to compare against when the username does not exist, so that
 * both outcomes cost the same time.
 *
 * Derived at startup rather than pasted in as a literal: every published bcrypt
 * hash is a hash of a published password, and hard-coding one means shipping a
 * value somebody can look up. One bcrypt at boot is cheaper than that question.
 * Cost 10 to match how real passwords are hashed here, so the timings match.
 */
const DUMMY_HASH = bcrypt.hashSync(crypto.randomBytes(32).toString('hex'), 10);

/* Throttle login attempts to blunt brute-force/credential-stuffing. */
const loginLimiter = rateLimit({
    windowMs: 15 * 60 * 1000,
    max: 10,
    standardHeaders: true,
    legacyHeaders: false,
    message: { error: 'Too many login attempts. Try again later.' },
});

function auth(req, res, next) {
    const t = req.headers.authorization?.replace('Bearer ', '');
    if (!t) return res.status(401).json({ error: 'No token' });
    try {
        req.user = jwt.verify(t, JWT_SECRET);
        next();
    } catch {
        res.status(401).json({ error: 'Invalid token' });
    }
}

function logActivity(adminId, action, targetType, targetId, detail) {
    getDb()
        .prepare(
            'INSERT INTO activity_log (admin_id,action,target_type,target_id,detail) VALUES (?,?,?,?,?)',
        )
        .run(adminId, action, targetType, targetId, detail);
}

/* ── Auth ──────────────────────────────────────────────────────────── */

router.post('/login', loginLimiter, (req, res) => {
    const { username, password } = req.body;
    const user = getDb().prepare('SELECT * FROM admin_users WHERE username=?').get(username);
    /*
     * Always run a comparison, even with no such user. Short-circuiting on
     * `!user` returned in microseconds while a real username took the ~100ms
     * bcrypt costs, which tells anyone timing it which usernames exist.
     * DUMMY_HASH is a valid bcrypt hash of a value nothing can supply.
     */
    const ok = bcrypt.compareSync(password ?? '', user ? user.password : DUMMY_HASH);
    if (!user || !ok) return res.status(401).json({ error: 'Invalid credentials' });
    const token = jwt.sign(
        { id: user.id, username: user.username, role: user.role, name: user.name },
        JWT_SECRET,
        { expiresIn: '7d' },
    );
    res.json({
        token,
        user: {
            id: user.id,
            username: user.username,
            role: user.role,
            name: user.name,
            avatar_color: user.avatar_color,
        },
    });
});

/* ── Dashboard ─────────────────────────────────────────────────────── */

router.get('/dashboard', auth, (req, res) => {
    const db = getDb();
    const s = {
        customers: db.prepare('SELECT COUNT(*) as c FROM customers').get().c,
        active_custs: db.prepare("SELECT COUNT(*) as c FROM customers WHERE status='active'").get()
            .c,
        installations: db.prepare('SELECT COUNT(*) as c FROM installations').get().c,
        inst_online: db.prepare('SELECT COUNT(*) as c FROM installations WHERE online=1').get().c,
        devices: db.prepare('SELECT COUNT(*) as c FROM devices').get().c,
        dev_online: db.prepare('SELECT COUNT(*) as c FROM devices WHERE online=1').get().c,
        open_tickets: db
            .prepare(
                "SELECT COUNT(*) as c FROM support_tickets WHERE status IN ('open','in_progress')",
            )
            .get().c,
        critical: db
            .prepare(
                "SELECT COUNT(*) as c FROM support_tickets WHERE priority='critical' AND status NOT IN ('resolved','closed')",
            )
            .get().c,
        // Breakdown by device role
        device_roles: db
            .prepare(
                'SELECT role, COUNT(*) as count, SUM(online) as online_count FROM devices GROUP BY role',
            )
            .all(),
        // Firmware distribution
        fw_versions: db
            .prepare(
                'SELECT fw_version, COUNT(*) as count FROM installations WHERE fw_version IS NOT NULL GROUP BY fw_version ORDER BY count DESC',
            )
            .all(),
        // Customers by country
        countries: db
            .prepare(
                "SELECT country, COUNT(*) as count FROM customers WHERE country IS NOT NULL AND country != '' GROUP BY country ORDER BY count DESC LIMIT 10",
            )
            .all(),
        // Recent activity
        activity: db
            .prepare(
                'SELECT a.*, u.name as admin_name FROM activity_log a LEFT JOIN admin_users u ON u.id=a.admin_id ORDER BY a.created_at DESC LIMIT 15',
            )
            .all(),
        // Urgent tickets
        urgent_tickets: db
            .prepare(
                `SELECT t.*, c.name as cname, c.email as cemail FROM support_tickets t LEFT JOIN customers c ON c.id=t.customer_id WHERE t.status IN ('open','in_progress') ORDER BY CASE t.priority WHEN 'critical' THEN 0 WHEN 'high' THEN 1 WHEN 'normal' THEN 2 ELSE 3 END, t.created_at DESC LIMIT 8`,
            )
            .all(),
        // Offline installations (needs attention)
        offline_insts: db
            .prepare(
                'SELECT i.*, c.name as cname FROM installations i JOIN customers c ON c.id=i.customer_id WHERE i.online=0 AND i.last_heartbeat IS NOT NULL ORDER BY i.last_heartbeat DESC LIMIT 5',
            )
            .all(),
    };
    // Plan distribution
    s.plans = db.prepare('SELECT plan, COUNT(*) as count FROM customers GROUP BY plan').all();
    res.json(s);
});

/* ── Customers ─────────────────────────────────────────────────────── */

router.get('/customers', auth, (req, res) => {
    const db = getDb();
    const { search, status, sort } = req.query;
    let q = `SELECT c.*, COUNT(DISTINCT i.id) as inst_count, COUNT(DISTINCT d.id) as dev_count, SUM(CASE WHEN d.online=1 THEN 1 ELSE 0 END) as dev_online
             FROM customers c LEFT JOIN installations i ON i.customer_id=c.id LEFT JOIN devices d ON d.installation_id=i.id`;
    const where = [];
    const params = [];
    if (search) {
        where.push('(c.name LIKE ? OR c.email LIKE ? OR c.phone LIKE ?)');
        params.push(`%${search}%`, `%${search}%`, `%${search}%`);
    }
    if (status && status !== 'all') {
        where.push('c.status=?');
        params.push(status);
    }
    if (where.length) q += ' WHERE ' + where.join(' AND ');
    q += ' GROUP BY c.id';
    q +=
        sort === 'name'
            ? ' ORDER BY c.name'
            : sort === 'devices'
              ? ' ORDER BY dev_count DESC'
              : ' ORDER BY c.created_at DESC';
    res.json(db.prepare(q).all(...params));
});

router.get('/customers/:id', auth, (req, res) => {
    const db = getDb();
    const c = db.prepare('SELECT * FROM customers WHERE id=?').get(req.params.id);
    if (!c) return res.status(404).json({ error: 'Not found' });
    c.installations = db
        .prepare(
            `SELECT i.*, COUNT(d.id) as dev_count, SUM(CASE WHEN d.online=1 THEN 1 ELSE 0 END) as dev_online FROM installations i LEFT JOIN devices d ON d.installation_id=i.id WHERE i.customer_id=? GROUP BY i.id`,
        )
        .all(c.id);
    c.tickets = db
        .prepare('SELECT * FROM support_tickets WHERE customer_id=? ORDER BY created_at DESC')
        .all(c.id);
    c.activity = db
        .prepare(
            "SELECT * FROM activity_log WHERE target_type='customer' AND target_id=? ORDER BY created_at DESC LIMIT 20",
        )
        .all(c.id);
    res.json(c);
});

router.post('/customers', auth, (req, res) => {
    const { email, name, phone, country, city, plan, notes } = req.body;
    if (!email || !name) return res.status(400).json({ error: 'Email and name required' });
    try {
        const r = getDb()
            .prepare(
                'INSERT INTO customers (email,name,phone,country,city,plan,notes) VALUES (?,?,?,?,?,?,?)',
            )
            .run(
                email,
                name,
                phone || null,
                country || null,
                city || null,
                plan || 'starter',
                notes || null,
            );
        logActivity(
            req.user.id,
            'customer_added',
            'customer',
            r.lastInsertRowid,
            `Added ${name} (${email})`,
        );
        res.json({ id: r.lastInsertRowid });
    } catch (e) {
        res.status(400).json({
            error: e.message.includes('UNIQUE') ? 'Email already exists' : e.message,
        });
    }
});

router.put('/customers/:id', auth, (req, res) => {
    const db = getDb();
    const old = db.prepare('SELECT * FROM customers WHERE id=?').get(req.params.id);
    if (!old) return res.status(404).json({ error: 'Not found' });
    const { name, email, phone, country, city, plan, status, notes } = req.body;
    db.prepare(
        'UPDATE customers SET name=?,email=?,phone=?,country=?,city=?,plan=?,status=?,notes=? WHERE id=?',
    ).run(
        name || old.name,
        email || old.email,
        phone ?? old.phone,
        country ?? old.country,
        city ?? old.city,
        plan || old.plan,
        status || old.status,
        notes ?? old.notes,
        req.params.id,
    );
    if (status && status !== old.status)
        logActivity(
            req.user.id,
            'customer_status',
            'customer',
            old.id,
            `${old.name}: ${old.status} → ${status}`,
        );
    res.json({ ok: true });
});

router.delete('/customers/:id', auth, requireCan('customer:delete'), (req, res) => {
    const c = getDb().prepare('SELECT name FROM customers WHERE id=?').get(req.params.id);
    getDb().prepare('DELETE FROM customers WHERE id=?').run(req.params.id);
    if (c)
        logActivity(
            req.user.id,
            'customer_deleted',
            'customer',
            req.params.id,
            `Deleted ${c.name}`,
        );
    res.json({ ok: true });
});

/* ── Installations ─────────────────────────────────────────────────── */

router.get('/installations', auth, (req, res) => {
    const { customer_id, online } = req.query;
    let q = `SELECT i.*, c.name as cname, c.email as cemail, COUNT(d.id) as dev_count, SUM(CASE WHEN d.online=1 THEN 1 ELSE 0 END) as dev_online
             FROM installations i JOIN customers c ON c.id=i.customer_id LEFT JOIN devices d ON d.installation_id=i.id`;
    const w = [];
    const p = [];
    if (customer_id) {
        w.push('i.customer_id=?');
        p.push(customer_id);
    }
    if (online === '1') w.push('i.online=1');
    if (online === '0') w.push('i.online=0');
    if (w.length) q += ' WHERE ' + w.join(' AND ');
    q += ' GROUP BY i.id ORDER BY i.last_heartbeat DESC';
    res.json(
        getDb()
            .prepare(q)
            .all(...p),
    );
});

router.get('/installations/:id', auth, (req, res) => {
    const db = getDb();
    const i = db
        .prepare(
            'SELECT i.*, c.name as cname, c.email as cemail FROM installations i JOIN customers c ON c.id=i.customer_id WHERE i.id=?',
        )
        .get(req.params.id);
    if (!i) return res.status(404).json({ error: 'Not found' });
    i.devices = db.prepare('SELECT * FROM devices WHERE installation_id=? ORDER BY role').all(i.id);
    i.recent_logs = db
        .prepare(
            'SELECT dl.*, d.name as dname, d.role FROM device_logs dl JOIN devices d ON d.id=dl.device_id WHERE d.installation_id=? ORDER BY dl.created_at DESC LIMIT 30',
        )
        .all(i.id);
    res.json(i);
});

router.post('/installations', auth, (req, res) => {
    const { customer_id, name, address, controller_mac, notes } = req.body;
    const r = getDb()
        .prepare(
            'INSERT INTO installations (customer_id,name,address,controller_mac,notes) VALUES (?,?,?,?,?)',
        )
        .run(customer_id, name || 'Home', address, controller_mac, notes);
    logActivity(
        req.user.id,
        'installation_added',
        'installation',
        r.lastInsertRowid,
        `New installation for customer #${customer_id}`,
    );
    res.json({ id: r.lastInsertRowid });
});

router.put('/installations/:id', auth, (req, res) => {
    const { name, address, notes, mqtt_host, wifi_ssid } = req.body;
    getDb()
        .prepare(
            'UPDATE installations SET name=COALESCE(?,name), address=COALESCE(?,address), notes=COALESCE(?,notes), mqtt_host=COALESCE(?,mqtt_host), wifi_ssid=COALESCE(?,wifi_ssid) WHERE id=?',
        )
        .run(name, address, notes, mqtt_host, wifi_ssid, req.params.id);
    res.json({ ok: true });
});

/* ── Devices ──────────────────────────────────────────────────────── */

router.get('/devices', auth, (req, res) => {
    const { role, online, installation_id, search } = req.query;
    /* LEFT JOIN: a device exists in the fleet before anyone links it to an
     * installation, and support must still be able to find it by uid. An
     * INNER JOIN would silently hide exactly the devices most likely to be
     * the subject of a support call. */
    let q = `SELECT d.*, i.name as iname, c.name as cname FROM devices d LEFT JOIN installations i ON i.id=d.installation_id LEFT JOIN customers c ON c.id=i.customer_id`;
    const w = [];
    const p = [];
    if (role) {
        w.push('d.role=?');
        p.push(role);
    }
    if (online === '1') w.push('d.online=1');
    if (online === '0') w.push('d.online=0');
    if (installation_id) {
        w.push('d.installation_id=?');
        p.push(installation_id);
    }
    if (search) {
        w.push('(d.name LIKE ? OR d.uid LIKE ? OR d.mac LIKE ?)');
        p.push(`%${search}%`, `%${search}%`, `%${search}%`);
    }
    if (w.length) q += ' WHERE ' + w.join(' AND ');
    q += ' ORDER BY d.last_seen DESC';
    res.json(
        getDb()
            .prepare(q)
            .all(...p),
    );
});

router.get('/devices/:id', auth, (req, res) => {
    const db = getDb();
    const d = db
        .prepare(
            'SELECT d.*, i.name as iname, i.controller_ip, c.name as cname FROM devices d LEFT JOIN installations i ON i.id=d.installation_id LEFT JOIN customers c ON c.id=i.customer_id WHERE d.id=?',
        )
        .get(req.params.id);
    if (!d) return res.status(404).json({ error: 'Not found' });
    d.logs = db
        .prepare('SELECT * FROM device_logs WHERE device_id=? ORDER BY created_at DESC LIMIT 50')
        .all(d.id);
    res.json(d);
});

/* ── Tickets ──────────────────────────────────────────────────────── */

router.get('/tickets', auth, (req, res) => {
    const { status, priority, search } = req.query;
    /* LEFT JOIN on customers: auto-raised tickets for a device that is not yet
     * linked to an installation have no customer, and an INNER JOIN would hide
     * them from the queue entirely - silently dropping exactly the alerts the
     * panel raised itself. */
    let q = `SELECT t.*, c.name as cname, c.email as cemail, a.name as assigned_name, i.name as iname
             FROM support_tickets t LEFT JOIN customers c ON c.id=t.customer_id LEFT JOIN admin_users a ON a.id=t.assigned_to LEFT JOIN installations i ON i.id=t.installation_id`;
    const w = [];
    const p = [];
    if (status && status !== 'all') {
        w.push('t.status=?');
        p.push(status);
    }
    if (priority && priority !== 'all') {
        w.push('t.priority=?');
        p.push(priority);
    }
    // COALESCE so a ticket with no customer (auto-raised for an unattached
    // device) still matches on its subject instead of being filtered out by
    // the NULL comparison.
    if (search) {
        w.push("(t.subject LIKE ? OR COALESCE(c.name, '') LIKE ?)");
        p.push(`%${search}%`, `%${search}%`);
    }
    if (w.length) q += ' WHERE ' + w.join(' AND ');
    q +=
        " ORDER BY CASE t.priority WHEN 'critical' THEN 0 WHEN 'high' THEN 1 WHEN 'normal' THEN 2 ELSE 3 END, t.created_at DESC";
    res.json(
        getDb()
            .prepare(q)
            .all(...p),
    );
});

router.get('/tickets/:id', auth, (req, res) => {
    const db = getDb();
    const t = db
        .prepare(
            'SELECT t.*, c.name as cname, c.email as cemail, a.name as assigned_name FROM support_tickets t LEFT JOIN customers c ON c.id=t.customer_id LEFT JOIN admin_users a ON a.id=t.assigned_to WHERE t.id=?',
        )
        .get(req.params.id);
    if (!t) return res.status(404).json({ error: 'Not found' });
    t.messages = db
        .prepare('SELECT * FROM ticket_messages WHERE ticket_id=? ORDER BY created_at')
        .all(t.id);
    if (t.installation_id)
        t.installation = db
            .prepare('SELECT * FROM installations WHERE id=?')
            .get(t.installation_id);
    if (t.device_id) t.device = db.prepare('SELECT * FROM devices WHERE id=?').get(t.device_id);
    res.json(t);
});

router.post('/tickets', auth, (req, res) => {
    const { customer_id, installation_id, device_id, subject, description, priority } = req.body;
    const r = getDb()
        .prepare(
            'INSERT INTO support_tickets (customer_id,installation_id,device_id,subject,description,priority,assigned_to) VALUES (?,?,?,?,?,?,?)',
        )
        .run(
            customer_id,
            installation_id || null,
            device_id || null,
            subject,
            description,
            priority || 'normal',
            req.user.id,
        );
    logActivity(req.user.id, 'ticket_created', 'ticket', r.lastInsertRowid, subject);
    res.json({ id: r.lastInsertRowid });
});

router.put('/tickets/:id', auth, (req, res) => {
    const db = getDb();
    const old = db.prepare('SELECT * FROM support_tickets WHERE id=?').get(req.params.id);
    const { status, priority, assigned_to } = req.body;
    const resolved =
        status === 'resolved' && old.status !== 'resolved' ? new Date().toISOString() : null;
    db.prepare(
        "UPDATE support_tickets SET status=COALESCE(?,status), priority=COALESCE(?,priority), assigned_to=COALESCE(?,assigned_to), updated_at=datetime('now'), resolved_at=COALESCE(?,resolved_at) WHERE id=?",
    ).run(status, priority, assigned_to, resolved, req.params.id);
    if (status && status !== old.status)
        logActivity(req.user.id, `ticket_${status}`, 'ticket', old.id, old.subject);
    res.json({ ok: true });
});

router.post('/tickets/:id/message', auth, (req, res) => {
    const { message } = req.body;
    getDb()
        .prepare('INSERT INTO ticket_messages (ticket_id,sender,message) VALUES (?,?,?)')
        .run(req.params.id, req.user.name, message);
    getDb()
        .prepare("UPDATE support_tickets SET updated_at=datetime('now') WHERE id=?")
        .run(req.params.id);
    res.json({ ok: true });
});

/* ── Activity Feed ─────────────────────────────────────────────────── */

router.get('/activity', auth, (req, res) => {
    res.json(
        getDb()
            .prepare(
                'SELECT a.*, u.name as admin_name FROM activity_log a LEFT JOIN admin_users u ON u.id=a.admin_id ORDER BY a.created_at DESC LIMIT 50',
            )
            .all(),
    );
});

/* ── Quick search (global) ─────────────────────────────────────────── */

router.get('/search', auth, (req, res) => {
    const { q } = req.query;
    if (!q || q.length < 2) return res.json({ customers: [], devices: [], tickets: [] });
    const db = getDb();
    const like = `%${q}%`;
    res.json({
        customers: db
            .prepare(
                'SELECT id, name, email, status FROM customers WHERE name LIKE ? OR email LIKE ? LIMIT 5',
            )
            .all(like, like),
        devices: db
            .prepare(
                'SELECT d.id, d.name, d.mac, d.role, i.name as iname FROM devices d JOIN installations i ON i.id=d.installation_id WHERE d.name LIKE ? OR d.mac LIKE ? LIMIT 5',
            )
            .all(like, like),
        tickets: db
            .prepare(
                'SELECT id, subject, status, priority FROM support_tickets WHERE subject LIKE ? LIMIT 5',
            )
            .all(like),
    });
});

/* ── Device state is mirrored, not received ────────────────────────────
 *
 * There was a `POST /heartbeat` here that ESP32 controllers posted to
 * directly. It made this panel a second device API with its own device table,
 * fed independently of the cloud backend, and the two could disagree about
 * whether a device was online or even existed.
 *
 * Devices now talk only to the cloud backend. src/fleet-sync.js polls its
 * read-only /fleet endpoint and folds the result into the local mirror.
 * See docs/architecture/BACKEND-BOUNDARY.md.
 * ─────────────────────────────────────────────────────────────────────── */

/* ── Lookups ──────────────────────────────────────────────────────── */

router.get('/admin-users', auth, (req, res) => {
    res.json(getDb().prepare('SELECT id,username,role,name,avatar_color FROM admin_users').all());
});

module.exports = { router, auth };
