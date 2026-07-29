const express = require('express');
const cors = require('cors');
const path = require('path');
const { initDb, runMaintenance } = require('./database');
const { router } = require('./routes');
const { startFleetSync } = require('./fleet-sync');

const PORT = process.env.PORT || 3000;
const app = express();

/* CORS: restrict to an explicit allowlist when ALLOWED_ORIGINS is set
 * (comma-separated). Without it we allow all origins for local dev, but warn
 * loudly in production so a deploy isn't accidentally left wide open. */
const ALLOWED_ORIGINS = (process.env.ALLOWED_ORIGINS || '')
    .split(',')
    .map((s) => s.trim())
    .filter(Boolean);
if (ALLOWED_ORIGINS.length) {
    app.use(cors({ origin: ALLOWED_ORIGINS }));
} else {
    if (process.env.NODE_ENV === 'production') {
        console.warn('⚠ ALLOWED_ORIGINS not set — CORS is open to all origins in production.');
    }
    app.use(cors());
}
app.use(express.json());
app.use('/api', router);
app.use(express.static(path.join(__dirname, '..', 'public')));
app.get('*', (req, res) => res.sendFile(path.join(__dirname, '..', 'public', 'index.html')));

initDb();

/* Only start listening (and run background maintenance) when launched
 * directly — tests import `app` and drive it in-process instead. */
if (require.main === module) {
    // Age out installations that stopped phoning home. Device liveness is
    // owned by the cloud backend and arrives via fleet-sync.
    setInterval(runMaintenance, 120000);

    // Mirror device state from the cloud backend. This panel never receives
    // device traffic directly - see docs/architecture/BACKEND-BOUNDARY.md.
    startFleetSync();

    app.listen(PORT, () => {
        console.log(`\n  ┌─────────────────────────────────┐`);
        console.log(`  │   SmartHome Admin Panel          │`);
        console.log(`  │   http://localhost:${PORT}          │`);
        console.log(`  │   Login: see ADMIN_* env / seed   │`);
        console.log(`  └─────────────────────────────────┘\n`);
    });
}

module.exports = { app };
