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

// Auto-mark offline devices every 2 minutes
setInterval(runMaintenance, 120000);

app.listen(PORT, () => {
    console.log(`\n  ┌─────────────────────────────────┐`);
    console.log(`  │   SmartHome Admin Panel          │`);
    console.log(`  │   http://localhost:${PORT}          │`);
    console.log(`  │   Login: admin / admin123        │`);
    console.log(`  └─────────────────────────────────┘\n`);
});
