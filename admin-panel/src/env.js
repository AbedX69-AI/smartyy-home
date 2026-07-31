/**
 * Load `.env` into process.env.
 *
 * WHY THIS EXISTS
 * ---------------
 * The README, the deployment guide and `.env.example` all told you to
 * `cp .env.example .env` — and nothing read the file. Every variable in it was
 * ignored, silently. The visible symptom was that the admin password from
 * `.env` never worked, because the seeder saw no `ADMIN_PASSWORD`, generated a
 * random one, and printed it once to a console nobody was watching.
 *
 * Not `dotenv`: this is twenty lines, it is the only thing the panel needed
 * from it, and doing it here means it is covered by the panel's own tests
 * rather than assumed to work.
 *
 * Deliberately does NOT override variables already in the environment. A real
 * deployment sets them through systemd, Docker or a secret manager, and a
 * stale `.env` left in the working directory must never quietly win.
 */
const fs = require('node:fs');
const path = require('node:path');

/**
 * @param {string} file  Path to the env file. Missing is not an error.
 * @returns {string[]}   Names of the variables actually applied.
 */
function loadEnv(file = path.join(__dirname, '..', '.env')) {
    let text;
    try {
        text = fs.readFileSync(file, 'utf8');
    } catch {
        return []; // no .env is the normal case in production
    }

    const applied = [];
    for (const raw of text.split('\n')) {
        const line = raw.trim();
        if (!line || line.startsWith('#')) continue;

        const eq = line.indexOf('=');
        if (eq === -1) continue;

        const key = line
            .slice(0, eq)
            .trim()
            .replace(/^export\s+/, '');
        if (!key) continue;

        let value = line.slice(eq + 1).trim();

        // Strip one matching pair of surrounding quotes, so a value with
        // spaces or a trailing comment marker survives intact.
        if (
            (value.startsWith('"') && value.endsWith('"') && value.length > 1) ||
            (value.startsWith("'") && value.endsWith("'") && value.length > 1)
        ) {
            value = value.slice(1, -1);
        }

        // The real environment always wins.
        if (process.env[key] === undefined) {
            process.env[key] = value;
            applied.push(key);
        }
    }
    return applied;
}

module.exports = { loadEnv };
