# 4. cloud-backend is the only device API

**Status:** Accepted
**Date:** 2026-07-29

## Context

Two backends had grown independently:

- `cloud-backend` (FastAPI) — auth, device claiming, telemetry, OTA, guest
  access. The phone app talks to it.
- `admin-panel` (Node/Express) — customers, installations, support tickets.
  Staff use it.

Most of the overlap was harmless; they serve different audiences and keep
separate auth for good reason. But `admin-panel` also exposed
`POST /heartbeat`, and ESP32 controllers posted to it **directly**.

That made it a second device API with a second device table, populated
independently. The two could disagree about whether a device was online, what
firmware it ran, or whether it existed — and nothing reconciled them.

## Decision

`cloud-backend` is the only service devices and the phone app talk to.
`admin-panel` becomes a read-only observer: it polls a new service-authed
`GET /fleet` and mirrors the result locally.

The mirror is disposable. Only customers, installations and tickets are unique
to the panel.

## Consequences

- One writer for device state, so drift is structurally impossible rather than
  merely discouraged.
- `/fleet` has no write methods, and a test fails the build if one is added.
- A separate `FLEET_KEY`, distinct from `PROVISION_KEY`. The fleet key lives in
  an internal web app and is the more exposed of the two; if it also opened
  provisioning, leaking it would let an attacker mint device identities.
- Auto-tickets now fire on the online→offline transition rather than on a
  rising error count, because the panel no longer receives error counters.
- A cloud backend that is briefly unreachable degrades the panel to stale data
  rather than taking it down.
