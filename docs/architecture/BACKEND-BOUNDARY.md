# Backend boundary: cloud-backend vs admin-panel

**Status:** decided, implemented
**Date:** 2026-07-29

## The short version

`cloud-backend` (FastAPI) is the **only** service that devices and the phone
app talk to. `admin-panel` (Node/Express) is an **internal ops tool** that
observes device state and owns customer, installation and ticket records.

```
   ESP32 devices ──┐
                   ├──► cloud-backend ──► phone app
   phone app ──────┘         │
                             │ GET /fleet   (read-only, X-Fleet-Key)
                             ▼
                        admin-panel ──► support staff browser
                             │
                             └── owns: customers, installations, tickets
```

## Why this needed deciding

The two services grew independently and overlapped. Most of the overlap was
harmless — they serve different audiences and have separate auth for good
reason — but one piece was not: `admin-panel` exposed `POST /heartbeat`, and
ESP32 controllers posted to it **directly**.

That made it a second device API with a second device table, populated
independently of `cloud-backend`. The two could disagree about whether a
device was online, what firmware it ran, or whether it existed at all, and
nothing reconciled them. Any future feature touching device state had to be
built twice or it would drift.

## What changed

| Before                                              | After                                                       |
| --------------------------------------------------- | ----------------------------------------------------------- |
| Devices POST to `admin-panel /api/heartbeat`        | Devices talk only to `cloud-backend`                        |
| `admin-panel` owns a device table fed by heartbeats | `admin-panel` mirrors `cloud-backend`'s `/fleet`            |
| Device rows keyed on `(installation_id, mac)`       | Keyed on `uid`, the system-wide identity                    |
| `installation_id` `NOT NULL`                        | Nullable — a device exists before anyone links it to a site |
| Auto-ticket on rising `error_count`                 | Auto-ticket on the online → offline transition              |

`admin-panel/src/fleet-sync.js` polls `GET /fleet` every 60s (configurable)
and folds the result into the local mirror.

## Who owns what

| Data                                      | Owner         | Notes                                         |
| ----------------------------------------- | ------------- | --------------------------------------------- |
| Users, auth for the phone app             | cloud-backend | JWT                                           |
| Device identity, claim codes, device keys | cloud-backend | Secrets never leave it                        |
| Telemetry, OTA firmware, push tokens      | cloud-backend |                                               |
| Guest access grants                       | cloud-backend |                                               |
| Device liveness / firmware version        | cloud-backend | Mirrored into admin-panel                     |
| Customers, installations                  | admin-panel   | No representation in cloud-backend            |
| Support tickets, activity log             | admin-panel   |                                               |
| Staff accounts                            | admin-panel   | Separate from end-user accounts, deliberately |

The mirror is **disposable**. Deleting every row in `admin-panel`'s `devices`
table loses nothing — the next poll rebuilds it. Only the ops-owned tables
carry unique data, so that is what backups need to cover.

## Why read-only

`/fleet` has no write methods, and `test_fleet_exposes_no_write_methods`
fails the build if one is ever added. Support staff observe device state;
they change customers and tickets. Keeping the direction of truth
one-directional is what stops the drift that motivated this in the first
place.

## The two service keys

| Key                     | Header            | Grants                                 |
| ----------------------- | ----------------- | -------------------------------------- |
| `SMARTYY_PROVISION_KEY` | `X-Provision-Key` | Mint device identities (manufacturing) |
| `SMARTYY_FLEET_KEY`     | `X-Fleet-Key`     | Read fleet state (ops panel)           |

They are **separate on purpose**. The fleet key lives in an internal web app
and is therefore the more exposed of the two; if it also opened provisioning,
leaking it would let an attacker mint device identities. Two tests pin this —
neither key is accepted in place of the other.

Both default to obvious dev values and log a warning on startup when
unchanged. Set them in production.

## Configuration

**cloud-backend** (`.env`):

```
SMARTYY_FLEET_KEY=<long random string>
```

**admin-panel** (environment):

```
SMARTYY_CLOUD_URL=http://cloud-backend:8000   # default http://localhost:8000
SMARTYY_FLEET_KEY=<same value as above>
SMARTYY_FLEET_POLL_MS=60000                   # default 60s
```

## Running the panel without the cloud backend

`tools/mock-cloud.js` serves a fake `/fleet` so the panel can be developed
standalone:

```bash
node tools/mock-cloud.js --port 8000 --devices 12
SMARTYY_CLOUD_URL=http://127.0.0.1:8000 npm start
```

A cloud backend that is unreachable does **not** take the panel down: the sync
logs a warning and retries on the next tick, and there is a test for that.

## What was explicitly not done

- **Merging the two services.** They have genuinely different audiences,
  languages and deployment shapes. The overlap was one endpoint, not an
  architecture.
- **Sharing a database.** The mirror is a cache with a clear direction of
  truth, which is easier to reason about than two writers on one schema.
- **Unifying the auth systems.** End users and support staff should not draw
  from the same identity store.
