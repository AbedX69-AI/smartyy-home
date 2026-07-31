// Must come first: everything below reads process.env at require time.
require('./env').loadEnv();

const express = require('express');
const cors = require('cors');
const path = require('path');
const { initDb, runMaintenance } = require('./database');
const { router } = require('./routes');
const { startFleetSync } = require('./fleet-sync');

const PORT = process.env.PORT || 3000;
const app = express();

/*
 * Security headers.
 *
 * This panel holds customer records and support tickets. It had no headers at
 * all, which left it framable and left the browser guessing content types.
 * Written out rather than pulling in helmet: it is a handful of lines and the
 * values deserve to be visible.
 */
app.use((req, res, next) => {
    res.setHeader('X-Content-Type-Options', 'nosniff');
    res.setHeader('X-Frame-Options', 'DENY');
    res.setHeader('Referrer-Policy', 'no-referrer');
    res.setHeader('Permissions-Policy', 'geolocation=(), microphone=(), camera=()');
    // The SPA is self-contained: its own scripts, its own styles, calls only
    // back to its own origin. 'unsafe-inline' for style-src because the built
    // page sets a few inline styles; scripts have no such exemption.
    res.setHeader(
        'Content-Security-Policy',
        "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; " +
            "img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'",
    );
    if (process.env.NODE_ENV === 'production') {
        res.setHeader('Strict-Transport-Security', 'max-age=31536000; includeSubDomains');
    }
    next();
});

/*
 * CORS: an explicit allowlist via ALLOWED_ORIGINS (comma-separated).
 *
 * Previously an unset allowlist in production only printed a warning and then
 * allowed every origin anyway. A warning in a log nobody reads is not a
 * control — refuse to start instead. Locally, unset still means open, which
 * is what makes development painless.
 */
const ALLOWED_ORIGINS = (process.env.ALLOWED_ORIGINS || '')
    .split(',')
    .map((s) => s.trim())
    .filter(Boolean);
if (ALLOWED_ORIGINS.length) {
    app.use(cors({ origin: ALLOWED_ORIGINS }));
} else if (process.env.NODE_ENV === 'production') {
    throw new Error(
        'ALLOWED_ORIGINS must be set in production (refusing to start with CORS open to all).',
    );
} else {
    app.use(cors());
}

/*
 * Body size cap. Every endpoint here takes a small JSON object; without a
 * limit an unauthenticated POST can make the process buffer whatever it is
 * sent.
 */
app.use(express.json({ limit: '64kb' }));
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
