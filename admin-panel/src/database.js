const Database = require('better-sqlite3');
const path = require('path');
const crypto = require('crypto');
const bcrypt = require('bcryptjs');

/* ADMIN_DB_PATH lets tests point at a throwaway DB (e.g. ':memory:'). */
const DB_PATH = process.env.ADMIN_DB_PATH || path.join(__dirname, '..', 'smarthome_admin.db');
let db;

function getDb() {
    if (!db) {
        db = new Database(DB_PATH);
        db.pragma('journal_mode = WAL');
        db.pragma('foreign_keys = ON');
    }
    return db;
}

function initDb() {
    const db = getDb();

    db.exec(`
        CREATE TABLE IF NOT EXISTS admin_users (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            username TEXT UNIQUE NOT NULL,
            password TEXT NOT NULL,
            role TEXT DEFAULT 'support',
            name TEXT,
            avatar_color TEXT DEFAULT '#4f8cff',
            created_at TEXT DEFAULT (datetime('now'))
        );

        CREATE TABLE IF NOT EXISTS customers (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            email TEXT UNIQUE NOT NULL,
            name TEXT NOT NULL,
            phone TEXT,
            country TEXT,
            city TEXT,
            plan TEXT DEFAULT 'starter',
            created_at TEXT DEFAULT (datetime('now')),
            last_seen TEXT,
            status TEXT DEFAULT 'active',
            notes TEXT
        );

        CREATE TABLE IF NOT EXISTS installations (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            customer_id INTEGER NOT NULL REFERENCES customers(id) ON DELETE CASCADE,
            name TEXT DEFAULT 'Home',
            address TEXT,
            controller_mac TEXT UNIQUE,
            controller_ip TEXT,
            fw_version TEXT,
            wifi_ssid TEXT,
            mqtt_host TEXT,
            device_count INTEGER DEFAULT 0,
            online INTEGER DEFAULT 0,
            last_heartbeat TEXT,
            created_at TEXT DEFAULT (datetime('now')),
            notes TEXT
        );

        /* Mirror of cloud-backend device state - see src/fleet-sync.js.
         * Keyed on the cloud uid, which is the system-wide device identity.
         * installation_id is nullable: a device exists in the fleet before
         * anyone links it to a customer site, and support still needs to
         * find it by uid in the meantime. */
        CREATE TABLE IF NOT EXISTS devices (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            uid TEXT NOT NULL UNIQUE,
            installation_id INTEGER REFERENCES installations(id) ON DELETE SET NULL,
            mac TEXT,
            name TEXT,
            role TEXT NOT NULL,
            fw_version TEXT DEFAULT '0.0.0',
            board_type TEXT,
            online INTEGER DEFAULT 0,
            last_seen TEXT,
            error_count INTEGER DEFAULT 0,
            uptime_hours REAL DEFAULT 0,
            notes TEXT,
            created_at TEXT DEFAULT (datetime('now'))
        );

        CREATE TABLE IF NOT EXISTS support_tickets (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            customer_id INTEGER REFERENCES customers(id) ON DELETE CASCADE,
            installation_id INTEGER REFERENCES installations(id),
            device_id INTEGER REFERENCES devices(id),
            subject TEXT NOT NULL,
            description TEXT,
            status TEXT DEFAULT 'open',
            priority TEXT DEFAULT 'normal',
            assigned_to INTEGER REFERENCES admin_users(id),
            created_at TEXT DEFAULT (datetime('now')),
            updated_at TEXT DEFAULT (datetime('now')),
            resolved_at TEXT
        );

        CREATE TABLE IF NOT EXISTS device_logs (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            device_id INTEGER NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
            event TEXT NOT NULL,
            detail TEXT,
            created_at TEXT DEFAULT (datetime('now'))
        );

        CREATE TABLE IF NOT EXISTS ticket_messages (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            ticket_id INTEGER NOT NULL REFERENCES support_tickets(id) ON DELETE CASCADE,
            sender TEXT NOT NULL,
            message TEXT NOT NULL,
            created_at TEXT DEFAULT (datetime('now'))
        );

        CREATE TABLE IF NOT EXISTS activity_log (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            admin_id INTEGER REFERENCES admin_users(id),
            action TEXT NOT NULL,
            target_type TEXT,
            target_id INTEGER,
            detail TEXT,
            created_at TEXT DEFAULT (datetime('now'))
        );

        CREATE INDEX IF NOT EXISTS idx_devices_inst ON devices(installation_id);
        CREATE INDEX IF NOT EXISTS idx_devices_uid ON devices(uid);
        CREATE INDEX IF NOT EXISTS idx_tickets_cust ON support_tickets(customer_id);
        CREATE INDEX IF NOT EXISTS idx_tickets_status ON support_tickets(status);
        CREATE INDEX IF NOT EXISTS idx_logs_device ON device_logs(device_id);
        CREATE INDEX IF NOT EXISTS idx_activity ON activity_log(created_at);
        CREATE INDEX IF NOT EXISTS idx_inst_mac ON installations(controller_mac);
    `);

    // Seed admin — credentials come from env. If no password is provided, a
    // strong random one is generated and printed ONCE (never a hardcoded default).
    const count = db.prepare('SELECT COUNT(*) as c FROM admin_users').get();
    if (count.c === 0) {
        const adminUser = process.env.ADMIN_USERNAME || 'admin';
        let adminPass = process.env.ADMIN_PASSWORD;
        let generated = false;
        if (!adminPass) {
            adminPass = crypto.randomBytes(12).toString('base64url');
            generated = true;
        }
        const hash = bcrypt.hashSync(adminPass, 10);
        db.prepare(
            'INSERT INTO admin_users (username,password,role,name,avatar_color) VALUES (?,?,?,?,?)',
        ).run(adminUser, hash, 'owner', adminUser, '#4f8cff');

        if (generated) {
            console.log(`\n  ⚠ Generated admin login — SAVE THIS NOW (shown once):`);
            console.log(`     username: ${adminUser}`);
            console.log(`     password: ${adminPass}`);
            console.log(`     (set ADMIN_PASSWORD in the environment to choose your own)\n`);
        }

        // Seed demo data so dashboard isn't empty
        seedDemoData(db);
    }

    console.log('Database ready:', DB_PATH);
}

function seedDemoData(db) {
    // Customers
    const custs = [
        ['ahmed.k@gmail.com', 'Ahmed Khalil', '+971501234567', 'UAE', 'Dubai', 'pro'],
        ['sarah.m@outlook.com', 'Sarah Mitchell', '+44207946000', 'UK', 'London', 'starter'],
        ['yuki.t@icloud.com', 'Yuki Tanaka', '+81312345678', 'Japan', 'Tokyo', 'pro'],
        ['maria.g@gmail.com', 'Maria Garcia', '+34911234567', 'Spain', 'Madrid', 'starter'],
        ['david.chen@qq.com', 'David Chen', '+8613912345678', 'China', 'Shanghai', 'enterprise'],
    ];
    const insertCust = db.prepare(
        "INSERT INTO customers (email,name,phone,country,city,plan,last_seen,status) VALUES (?,?,?,?,?,?,datetime('now'),?)",
    );
    for (const c of custs) insertCust.run(...c, 'active');

    // Installations
    const insts = [
        [
            1,
            'Villa',
            'Al Barsha, Dubai',
            'AA:BB:CC:DD:EE:01',
            '192.168.1.100',
            '2.1.0',
            'VillaNet',
            'homeassistant.local',
            6,
            1,
        ],
        [
            1,
            'Office',
            'DIFC, Dubai',
            'AA:BB:CC:DD:EE:02',
            '192.168.2.100',
            '2.1.0',
            'OfficeNet',
            'homeassistant.local',
            3,
            1,
        ],
        [
            2,
            'Home',
            '12 Baker St, London',
            'AA:BB:CC:DD:EE:03',
            '192.168.0.50',
            '2.0.0',
            'SarahWiFi',
            null,
            4,
            1,
        ],
        [
            3,
            'Apartment',
            'Shibuya, Tokyo',
            'AA:BB:CC:DD:EE:04',
            '10.0.0.1',
            '2.1.0',
            'YukiHome',
            'homeassistant.local',
            5,
            0,
        ],
        [
            4,
            'Piso',
            'Calle Mayor, Madrid',
            'AA:BB:CC:DD:EE:05',
            '192.168.1.1',
            '2.0.0',
            'MariaNet',
            null,
            3,
            1,
        ],
        [
            5,
            'Smart Office',
            'Pudong, Shanghai',
            'AA:BB:CC:DD:EE:06',
            '172.16.0.10',
            '2.1.0',
            'ChenCorp',
            'mqtt.local',
            8,
            1,
        ],
    ];
    const insertInst = db.prepare(
        "INSERT INTO installations (customer_id,name,address,controller_mac,controller_ip,fw_version,wifi_ssid,mqtt_host,device_count,online,last_heartbeat) VALUES (?,?,?,?,?,?,?,?,?,?,datetime('now',?))",
    );
    for (let i = 0; i < insts.length; i++) {
        insertInst.run(...insts[i], `-${i * 3} minutes`);
    }

    // Devices
    const roles = ['controller', 'light', 'garage', 'socket', 'sensor', 'room_ctrl'];
    const boards = ['ESP32-S3', 'ESP32-C6', 'ESP32-WROOM', 'ESP32-C6', 'ESP32-C6', 'ESP32-S3'];
    const insertDev = db.prepare(
        "INSERT INTO devices (uid,installation_id,mac,name,role,fw_version,board_type,online,last_seen) VALUES (?,?,?,?,?,?,?,?,datetime('now',?))",
    );
    for (let inst = 1; inst <= 6; inst++) {
        const count = insts[inst - 1][8];
        for (let d = 0; d < count; d++) {
            const role = roles[d % roles.length];
            const board = boards[d % boards.length];
            const mac = `DE:VI:CE:${inst.toString().padStart(2, '0')}:${d.toString().padStart(2, '0')}:FF`;
            const name = role.charAt(0).toUpperCase() + role.slice(1).replace('_', ' ');
            const online = Math.random() > 0.2 ? 1 : 0;
            // uid mirrors the cloud backend's format so demo rows look like
            // synced ones rather than a second, differently-shaped identity.
            const uid = `smartyy-demo${inst.toString().padStart(2, '0')}${d.toString().padStart(2, '0')}`;
            insertDev.run(
                uid,
                inst,
                mac,
                name,
                role,
                `2.${d % 2}.0`,
                board,
                online,
                `-${Math.floor(Math.random() * 60)} minutes`,
            );
        }
    }

    // Tickets
    const tickets = [
        [
            4,
            4,
            null,
            'Devices going offline randomly',
            'My sensor and light disconnect every few hours. Started after last firmware update.',
            'open',
            'high',
        ],
        [
            2,
            3,
            null,
            'Garage door not responding',
            'The garage door stopped responding to app commands yesterday.',
            'in_progress',
            'critical',
        ],
        [
            1,
            1,
            null,
            'Request: Add scheduling feature',
            'Would love to have time-based automation for lights.',
            'open',
            'low',
        ],
        [
            5,
            6,
            null,
            'MQTT connection drops',
            'MQTT bridge loses connection to broker every 30 minutes.',
            'resolved',
            'normal',
        ],
        [
            3,
            4,
            null,
            'Display flickering on room controller',
            'The GC9A01 display flickers when switching tabs.',
            'open',
            'normal',
        ],
    ];
    const insertTicket = db.prepare(
        "INSERT INTO support_tickets (customer_id,installation_id,device_id,subject,description,status,priority,assigned_to,created_at) VALUES (?,?,?,?,?,?,?,1,datetime('now',?))",
    );
    for (let i = 0; i < tickets.length; i++) {
        insertTicket.run(...tickets[i], `-${i * 2} days`);
    }

    // Activity log
    const activities = [
        [1, 'customer_added', 'customer', 5, 'Added David Chen (enterprise)'],
        [1, 'ticket_resolved', 'ticket', 4, 'Resolved: MQTT connection drops'],
        [1, 'firmware_pushed', 'installation', 1, 'OTA update v2.1.0 → Villa'],
        [1, 'ticket_assigned', 'ticket', 2, 'Assigned critical: Garage door'],
        [1, 'customer_added', 'customer', 4, 'Added Maria Garcia'],
    ];
    const insertAct = db.prepare(
        "INSERT INTO activity_log (admin_id,action,target_type,target_id,detail,created_at) VALUES (?,?,?,?,?,datetime('now',?))",
    );
    for (let i = 0; i < activities.length; i++) {
        insertAct.run(...activities[i], `-${i * 8} hours`);
    }

    console.log('Seeded demo data: 5 customers, 6 installations, 29 devices, 5 tickets');
}

// Auto-maintenance: mark installations offline if no heartbeat in 10 min
/**
 * Periodic housekeeping.
 *
 * Only installations are aged out here. Device liveness is owned by the cloud
 * backend and mirrored by fleet-sync; expiring it locally as well would mean
 * two clocks disagreeing, and the panel would show a device offline seconds
 * before the sync said otherwise.
 */
function runMaintenance() {
    const db = getDb();
    db.prepare(
        "UPDATE installations SET online=0 WHERE last_heartbeat < datetime('now', '-10 minutes') AND online=1",
    ).run();
}

module.exports = { getDb, initDb, runMaintenance };
