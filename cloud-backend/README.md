# Smartyy Home — Cloud Backend (mobile-app API)

The **optional** cloud layer for the mobile app. Local control of your devices never
depends on this server — this adds accounts, remote access (away from home), telemetry
history, command relay, and **OTA hosting** that plugs straight into the firmware's
`ota_manager` (which now requires HTTPS + verifies the server cert).

Built with **FastAPI + SQLModel** (SQLite by default). Single-process dev server; see the
scaling notes for production.

## Run it

```bash
cd cloud-backend
python3 -m venv .venv && source .venv/bin/activate
pip install -r requirements.txt
cp .env.example .env          # then edit secrets
uvicorn app.main:app --reload
```

- Interactive API docs (Swagger): http://localhost:8000/docs
- Health: http://localhost:8000/health

## Test

```bash
pip install pytest
pytest -q                     # runs the end-to-end smoke test
```

## What's in it

| Area      | Endpoints                                                                                                        |
| --------- | ---------------------------------------------------------------------------------------------------------------- |
| Auth      | `POST /auth/register`, `POST /auth/login` (JWT), `GET /auth/me`                                                  |
| Devices   | `POST /devices/provision` (factory), `POST /devices/claim` (pairing), `GET /devices`, `GET/PATCH /devices/{uid}` |
| Control   | `POST /devices/{uid}/command` (app, relay), `GET /devices/{uid}/pending` (device pulls)                          |
| Telemetry | `POST /telemetry` (device push), `GET /devices/{uid}/telemetry` (app history)                                    |
| OTA       | `POST /ota/{type}` (upload), `GET /ota/{type}/manifest.json`, `GET /ota/{type}/{file}`                           |
| Realtime  | `WS /ws/app?token=<jwt>` (live telemetry + command events, owner-scoped)                                         |

## Auth model

- **Users** (the app) authenticate with a JWT bearer token.
- **Devices** authenticate with two headers: `X-Device-Uid` and `X-Device-Key`. The
  `device_key` is minted once at `POST /devices/provision` and flashed into the unit — it is
  never exposed to the app. (This realises the "per-device secret" rule from
  `docs/FUTURE-PROOFING.md`.) Only its SHA-256 is stored, so a dump of the `device` table is
  not a set of working credentials. SHA-256 rather than bcrypt on purpose: the key is 192
  random bits, so a slow KDF buys nothing and would cost ~100 ms on every telemetry POST.
- **The realtime socket** authenticates too. `WS /ws/app` requires `?token=<jwt>` — a
  handshake cannot carry an `Authorization` header — and closes with 1008 without one. Every
  push is addressed to the user who owns the device it concerns; there is no broadcast.
  Serve it as `wss://` in production or the token ends up in proxy access logs.

## Database schema

Alembic owns it. `SQLModel.metadata.create_all` used to, which only ever
creates what is missing — it cannot alter or drop, so editing a model did
nothing to a database that already existed.

```bash
alembic upgrade head                              # apply
alembic revision --autogenerate -m "what changed" # after editing a model
alembic check                                     # do models and migrations agree?
```

The app runs `alembic upgrade head` on startup so dev needs no extra step.
Set `SMARTYY_AUTO_MIGRATE=0` in production and run it as a deploy step
instead — several workers racing to run the same DDL is not something to
leave to chance.

`alembic check` runs in CI, so editing a model and forgetting the migration
fails the build rather than surfacing later as a missing column.

## Running more than one worker

Command queues and realtime delivery are the two things a second worker would
not otherwise share. Both sit behind an interface with two implementations:

|                   | Default (no config) | `SMARTYY_REDIS_URL` set |
| ----------------- | ------------------- | ----------------------- |
| Command queues    | in process          | Redis lists             |
| Realtime events   | delivered directly  | Redis pub/sub           |
| Safe worker count | 1                   | many                    |

Why it matters: a device polls `/devices/{uid}/pending`. If the queue lives in
worker A's memory and the poll lands on worker B, the command is lost —
silently, and only under load.

WebSockets are a separate problem. A socket is an object, not data: worker A
cannot write to a socket held by worker B, whatever the backend. So sockets
stay local and the _event_ crosses workers — each one subscribes and delivers
to whatever sockets it happens to hold.

```bash
export SMARTYY_REDIS_URL=redis://localhost:6379/0
uvicorn app.main:app --workers 4
```

## How the device lifecycle works

1. **Factory:** `POST /devices/provision` mints `uid` + `claim_code` + `device_key`. Flash
   `device_key` into the unit; print `claim_code` (QR) on the box.
2. **Pairing:** the user scans the QR and calls `POST /devices/claim` — the device is now
   theirs.
3. **Telemetry:** the device posts readings to `POST /telemetry` with its headers; the app
   reads history and gets live updates over `WS /ws/app`.
4. **Control at home:** app talks to the device directly over the LAN (fast, local).
   **Control away:** app queues a command via the cloud; the device pulls it.
5. **OTA:** the device asks `GET /ota/{type}/manifest.json`, compares versions, and pulls the
   signed `.bin` — over HTTPS, with the cert verified by the hardened client.

## Production hardening checklist (before you ship)

- [ ] Set a strong `SMARTYY_SECRET_KEY`; never ship the dev default.
- [ ] Serve over **HTTPS** (TLS terminator / reverse proxy) — the firmware refuses plain HTTP.
- [ ] Move from SQLite to Postgres; back `pending_commands` + WS with Redis for multi-worker.
- [ ] Add an **admin role** check on `POST /ota/...` (any user can upload in this scaffold).
- [ ] Sign firmware images (Secure Boot V2) — TLS authenticates the server, signing
      authenticates the _image_. See `docs/SECURITY-HARDENING.md`.
- [ ] Rate-limit auth + telemetry; add request logging and monitoring.
- [ ] Restrict CORS to your real app origins (not `*`).

## Status (honest)

This is a **working, tested scaffold** — the full device lifecycle passes an end-to-end smoke
test (`tests/test_smoke.py`). It is a solid foundation, not a production deployment: see the
hardening checklist above before real users touch it.
