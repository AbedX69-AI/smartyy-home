const express = require('express');
const cors = require('cors');
const path = require('path');
const { initDb, runMaintenance } = require('./database');
const { router } = require('./routes');

const PORT = process.env.PORT || 3000;
const app = express();

app.use(cors());
app.use(express.json());
app.use('/api', router);
app.use(express.static(path.join(__dirname, '..', 'public')));
app.get('*', (req, res) => res.sendFile(path.join(__dirname, '..', 'public', 'index.html')));

initDb();

/* Only start listening (and run background maintenance) when launched
 * directly — tests import `app` and drive it in-process instead. */
if (require.main === module) {
    // Auto-mark offline devices every 2 minutes
    setInterval(runMaintenance, 120000);

    app.listen(PORT, () => {
        console.log(`\n  ┌─────────────────────────────────┐`);
        console.log(`  │   SmartHome Admin Panel          │`);
        console.log(`  │   http://localhost:${PORT}          │`);
        console.log(`  │   Login: admin / admin123        │`);
        console.log(`  └─────────────────────────────────┘\n`);
    });
}

module.exports = { app };
