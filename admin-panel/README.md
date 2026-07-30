# Admin panel

Internal ops tool. Customers, installations, support tickets — and a read-only
mirror of device health so support staff can see hardware state next to the
customer record.

**It is not a device API.** It never writes to a device and never talks to one.
Device state arrives by polling the cloud backend's `GET /fleet`. That
direction is deliberate and load-bearing: a leaked `SMARTYY_FLEET_KEY` cannot
be used to change anything. See
[`../docs/architecture/BACKEND-BOUNDARY.md`](../docs/architecture/BACKEND-BOUNDARY.md).

## Running it

```bash
npm install
cp .env.example .env     # SMARTYY_FLEET_KEY must match the backend's
npm start                # http://localhost:3000
npm test
```

No cloud backend to hand? Fake one:

```bash
node tools/mock-cloud.js --port 8000 --devices 12
```

## Configuration

| Variable                            | Required              | What it is                    |
| ----------------------------------- | --------------------- | ----------------------------- |
| `JWT_SECRET`                        | **yes** in production | Refuses to start without it   |
| `ALLOWED_ORIGINS`                   | **yes** in production | Refuses to start without it   |
| `SMARTYY_CLOUD_URL`                 | yes                   | Where to mirror `/fleet` from |
| `SMARTYY_FLEET_KEY`                 | yes                   | Must match the backend's      |
| `SMARTYY_FLEET_POLL_MS`             | no                    | Mirror interval               |
| `ADMIN_USERNAME` / `ADMIN_PASSWORD` | first run             | Seeds the initial admin       |
| `ADMIN_DB_PATH`                     | no                    | SQLite file location          |
| `PORT`                              | no                    | Default 3000                  |

Both "refuses to start" cases are deliberate. `ALLOWED_ORIGINS` used to print a
warning in production and then allow every origin anyway; a warning in a log
nobody reads is not a control.

## Layout

| File                  | What it holds                                     |
| --------------------- | ------------------------------------------------- |
| `src/server.js`       | Express setup, security headers, CORS, static SPA |
| `src/routes.js`       | The API. Everything but `/login` requires a JWT   |
| `src/database.js`     | SQLite schema, seeding, maintenance sweep         |
| `src/fleet-sync.js`   | Polls the cloud backend's `/fleet`                |
| `tools/mock-cloud.js` | Stand-in cloud backend for local work             |
| `public/`             | The single-page front end                         |

## Security

Login is bcrypt-checked and rate-limited; every other route needs a bearer
token. Responses carry `nosniff`, `DENY` framing, a strict CSP with no
`'unsafe-inline'` for scripts, and HSTS in production. Request bodies are
capped at 64 kB.

The device rows here are a **mirror**. Losing `admin.db` loses the customer and
ticket records — the device rows rebuild themselves from `/fleet`.
