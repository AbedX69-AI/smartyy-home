# Deployment and operations

How to run the cloud backend and admin panel somewhere real, and what to do
when they misbehave.

> **This is a proof of concept.** No certification, no manufacturing, no
> warranty. Everything below is the minimum for running it safely on your own
> hardware — not a production readiness checklist. Read
> [`../SECURITY-HARDENING.md`](../SECURITY-HARDENING.md) before exposing any
> of it to the internet.

---

## The dependency order

Nothing here is required for the house to work. Lights, panels and room
controllers keep running with all of it switched off — that is the point of
the architecture, and it is worth confirming you still believe it before
adding a server to the path.

```
devices  ──ESP-NOW──►  room controller  ──►  main controller
                                                   │ WiFi (optional)
                                                   ▼
                                            cloud-backend  ──►  phone app
                                                   │
                                              GET /fleet (read-only)
                                                   ▼
                                             admin-panel
```

---

## Cloud backend

### Environment

Every one of these has a development default that is safe locally and wrong in
production. The app logs a warning on startup for each still at its default.

| Variable                       | Required | What it is                                                |
| ------------------------------ | -------- | --------------------------------------------------------- |
| `SMARTYY_SECRET_KEY`           | **yes**  | JWT signing key. Anyone with it can mint any user's token |
| `SMARTYY_PROVISION_KEY`        | **yes**  | Lets a caller mint device identities. Manufacturing only  |
| `SMARTYY_FLEET_KEY`            | **yes**  | Read-only fleet mirror for the admin panel                |
| `SMARTYY_DB_URL`               | no       | Default `sqlite:///./smartyy.db`                          |
| `SMARTYY_FIRMWARE_DIR`         | no       | Where uploaded firmware lands. Back this up               |
| `SMARTYY_PUBLIC_ORIGIN`        | no       | `https://…`. Presence of this turns HSTS on               |
| `SMARTYY_CORS_ORIGINS`         | no       | Comma-separated allowlist. Defaults to localhost only     |
| `SMARTYY_REDIS_URL`            | no       | Set it to run more than one worker. See below             |
| `SMARTYY_AUTO_MIGRATE`         | no       | `0` in production; run migrations as a deploy step        |
| `SMARTYY_ACCESS_TOKEN_MINUTES` | no       | Default 720 (12 h)                                        |
| `SMARTYY_RATE_LIMIT`           | no       | `0` disables. Only tests should do that                   |

Generate secrets with something that is actually random:

```bash
python3 -c "import secrets; print(secrets.token_urlsafe(48))"
```

`PROVISION_KEY` and `FLEET_KEY` must be **different**. That is the whole reason
there are two: leaking the read-only ops key must not become the ability to
mint device identities.

### Migrations

Alembic owns the schema.

```bash
export SMARTYY_DB_URL=...
alembic upgrade head
```

The app runs this on startup so development needs no extra step. Set
`SMARTYY_AUTO_MIGRATE=0` in production and run it as an explicit deploy step —
several workers racing to run the same DDL is not something to leave to chance.

After editing a model:

```bash
alembic revision --autogenerate -m "what changed"
alembic check    # CI runs this; it fails if you forgot
```

### Running it

One worker, no extra services:

```bash
uvicorn app.main:app --host 0.0.0.0 --port 8000
```

More than one worker needs Redis, because command queues and realtime delivery
are otherwise per-process:

```bash
export SMARTYY_REDIS_URL=redis://localhost:6379/0
uvicorn app.main:app --workers 4
```

Without it, a device polling `/devices/{uid}/pending` may land on a worker that
does not hold its queue, and the command is lost — silently, and only under
load. There is no warning for this beyond a line in the startup log, so check
for it:

```
shared state in memory — run a single worker, or set SMARTYY_REDIS_URL
```

> Redis support is verified against `fakeredis`, not a real server. Worth one
> run against an actual Redis before relying on it.

### Behind a reverse proxy

Terminate TLS at the proxy and pass through. The two things that matter:

- **WebSockets must be proxied**, or the app silently loses realtime and looks
  fine otherwise. In nginx that is `proxy_set_header Upgrade`/`Connection`.
- **The JWT is in the query string** on `/ws/app?token=…`, because a WebSocket
  handshake cannot carry an `Authorization` header. It will land in access
  logs. Either strip the query string from logs for that path or accept it and
  keep token lifetimes short.

---

## Admin panel

| Variable                            | Required              | What it is                    |
| ----------------------------------- | --------------------- | ----------------------------- |
| `JWT_SECRET`                        | **yes** in production | Refuses to start without it   |
| `ALLOWED_ORIGINS`                   | **yes** in production | Refuses to start without it   |
| `SMARTYY_FLEET_KEY`                 | yes                   | Must match the backend's      |
| `SMARTYY_CLOUD_URL`                 | yes                   | Where to mirror `/fleet` from |
| `SMARTYY_FLEET_POLL_MS`             | no                    | Mirror interval               |
| `ADMIN_USERNAME` / `ADMIN_PASSWORD` | first run             | Seeds the initial admin       |
| `ADMIN_DB_PATH`                     | no                    | SQLite file location          |
| `PORT`                              | no                    | Default 3000                  |

Both "refuses to start" cases are deliberate. `ALLOWED_ORIGINS` previously
printed a warning and then allowed every origin anyway; a warning in a log
nobody reads is not a control.

`.env` in the panel's directory is read on startup, and anything already set
in the real environment wins over it — a stale file must not quietly override
systemd or Docker.

`ADMIN_PASSWORD` only seeds the first admin, while the users table is empty.
Once a database exists it is ignored, so recover with:

```bash
npm run reset-admin                        # random password, printed once
npm run reset-admin alice 'my-password'    # or choose one
```

Admin accounts have a **role**. `owner` may delete customers; `support` may not — deleting a
customer cascades to their installations, devices and tickets and cannot be undone from the UI.
Everything else is available to both, because creating tickets and editing installations is the
job. Seeding and `npm run reset-admin` both create `owner` accounts.

Until recently the role was decorative: it was in the schema, signed into every token, and
checked by nothing. If you created a support account before this, re-check what it can do.

The panel is **read-only with respect to devices**. It mirrors state from
`/fleet` and never writes to a device — so a leaked `FLEET_KEY` cannot be used
to change anything. See
[`../architecture/BACKEND-BOUNDARY.md`](../architecture/BACKEND-BOUNDARY.md).

---

## Remote control

The phone app queues a command with the cloud when it is away from home. The
controller drains that queue and relays over the protocol — it is the only
node with WiFi, so nothing else can.

Three settings in the controller's NVS turn it on:

| Key         | What it is                             |
| ----------- | -------------------------------------- |
| `cloud_url` | Cloud API root. **Must be `https://`** |
| `cloud_uid` | The controller's own cloud UID         |
| `cloud_key` | Its device key, from provisioning      |

With any of them unset the relay does not start and everything local carries
on working.

**Devices must be claimed through the controller**, not from the app:

```
POST /gateway/claim   { "claim_code": "...", "protocol_uid": 258 }
```

authenticated with the controller's device headers. That is the only moment
anything knows both the cloud UID (printed on the box) and the protocol UID
(assigned when the controller paired it), so it is where they get linked. A
device claimed the old way has a null `protocol_uid`; commands for it are
skipped with a warning in the log rather than queueing up forever.

---

## Firmware and OTA

Upload requires an admin account:

```bash
curl -X POST https://api.example.com/ota/smart_light \
  -H "Authorization: Bearer $ADMIN_JWT" \
  -F version=2.1.0 -F min_compatible=2.0.0 \
  -F file=@build/smart-light.bin
```

Devices then fetch `GET /ota/{type}/manifest.json` and pull the binary.

**It must be HTTPS.** `OTAManager` refuses anything else and verifies the
server certificate against the mbedTLS bundle. Firmware over an
unauthenticated channel is permanent, total control of the device, so this
fails closed. `-DOTA_ALLOW_INSECURE_HTTP=1` exists for bench work against a
local server and logs a warning on every use.

TLS proves you reached the right _server_. It does not prove the _binary_ is
yours — for that you need Secure Boot V2 and signed images, which is a set of
one-time efuse burns. See [`../SECURITY-HARDENING.md`](../SECURITY-HARDENING.md).

---

## Backups

Two SQLite databases, and one of them is not reconstructible.

- **`smartyy.db`** — accounts, device identities, guest grants, telemetry.
  Losing it means every device must be re-provisioned and re-claimed, because
  device keys are hashed and cannot be recovered.
- **`admin.db`** — customers, installations, tickets. Device rows in here are a
  mirror and rebuild themselves from `/fleet`; the customer records do not.

```bash
sqlite3 smartyy.db ".backup '/backups/smartyy-$(date +%F).db'"
```

Use `.backup` rather than copying the file: a plain `cp` of a live SQLite
database can capture a torn write.

---

## When something is wrong

### A device shows offline but is clearly powered

Check in this order:

1. Is it paired? An unpaired device announces and never heartbeats. `logs`
   on the controller will show it announcing.
2. Is it in a room? Heartbeats prefer the room controller, fall back to the
   main controller, and only broadcast if it knows neither.
3. Has the controller swept it stale? `DeviceDirectory::sweepStale()` runs
   once a second on the main loop.

### The phone app connects but never updates

Almost always the WebSocket. It needs a valid token in the query string and a
proxy that upgrades the connection. A 1008 close means the token was rejected —
the app deliberately does not retry that, because it cannot start working on
its own.

### Home Assistant shows a device that no longer exists

Its retained discovery config is still on the broker. The controller clears
these on unpair, but if the unit was unpaired while the broker was down:

```bash
mosquitto_pub -h <broker> -r -n -t 'homeassistant/light/smartyy_0101/config'
```

An empty retained payload is how MQTT discovery says "this entity is gone".

### Commands vanish under load

Multiple workers without Redis. See above.

---

## Health checks

```bash
curl https://api.example.com/health
# {"status":"ok","service":"smartyy-cloud","version":"0.1.0"}
```

That endpoint only proves the process is up. It does not check the database,
Redis, or whether the fleet is reachable — do not wire an autoscaler to it and
assume more.
