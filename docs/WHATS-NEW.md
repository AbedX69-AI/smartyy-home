# What's new — security, encryption & advanced app

This document summarizes the changes added in the July 2026 hardening + feature
pass, and the configuration each part needs.

## 1. Security hardening

### cloud-backend

- **`/devices/provision` is now gated** behind an `X-Provision-Key` header
  (`SMARTYY_PROVISION_KEY`). Manufacturing/provisioning tooling must send it.
- **OTA firmware upload requires an admin account.** `User.is_admin` was added;
  only admins can `POST /ota/{device_type}`.
- **CORS** defaults to an explicit localhost allowlist, never `*`. Set
  `SMARTYY_CORS_ORIGINS` (comma-separated) in production.
- **Auth rate limiting** via slowapi: login `10/min`, register `10/hour`.
  Disable in tests with `SMARTYY_RATE_LIMIT=0`.
- **Token lifetime** shortened from 30 days to 12h (`SMARTYY_ACCESS_TOKEN_MINUTES`).

Required env (see `cloud-backend/.env.example`):

```
SMARTYY_SECRET_KEY=<long random string>
SMARTYY_PROVISION_KEY=<long random string>
SMARTYY_CORS_ORIGINS=https://your-app-origin
SMARTYY_ACCESS_TOKEN_MINUTES=720
```

### admin-panel

- **No hardcoded JWT fallback** — `JWT_SECRET` is required in production
  (`NODE_ENV=production`); the server refuses to start without it.
- **No default `admin/admin123`** — credentials come from `ADMIN_USERNAME` /
  `ADMIN_PASSWORD`. If no password is set, a strong random one is generated and
  printed once at first startup.
- **CORS** restricted via `ALLOWED_ORIGINS`; **login rate-limited** (10 / 15 min).

## 2. Wireless encryption (firmware)

New component `components/wireless/secure_channel` wraps every Message Protocol
frame in **AES-256-GCM** — confidentiality, a 16-byte auth tag, and anti-replay
(per-sender counter, persisted to NVS so nonces never repeat across reboots).
It's wired into `MessageProtocol` send/receive, so ESP-NOW, LoRa and mesh all
inherit it from one place.

**Activation (per device):**

```cpp
SecureChannel::instance().begin();          // after nvs_flash_init()
uint8_t key[32] = { /* your shared network key */ };
SecureChannel::instance().setKey(key);      // once; persisted to NVS
```

Until a key is set it stays plaintext (backward-compatible) and logs a warning.
Once keyed, unauthenticated/replayed frames are dropped fail-secure.

> Not yet tested on hardware — verify on a bench pair before deploying.

## 3. Phone app — new capabilities

- **Home dashboard** — greeting, health strip (offline / automations / queued),
  All-on/off, favorites, room cards with whole-room control, recent activity.
- **Rooms** — group by room, control a whole room, per-device On/Off.
- **Automations** — client rule engine: time / sensor-threshold / device-offline
  triggers → run a scene or control a room. Edge-triggered (fires once per event).
- **Circadian lighting** — lights track a time-of-day brightness curve.
- **Away mode** — randomized evening light flips to simulate presence.
- **Energy** — telemetry history charts; cost estimate when a device reports a
  `power` (watts) metric, using the rate set in Settings.
- **Biometric app-lock** — Face/Touch ID gate; re-locks on background→active.
- **Offline queue** — commands sent while offline replay on reconnect/resume.
- **Guest access** — mint time-limited, device-scoped share codes; revoke anytime.
- **Encrypted token storage** — the JWT lives in the OS keychain (`expo-secure-store`),
  not AsyncStorage.

New deps: `expo-secure-store`, `expo-local-authentication` (run `npm install`).

## 4. New backend endpoints

- `POST /push/register` — store an Expo push token (auth). Sender helper included.
- `POST /guests` · `GET /guests` · `DELETE /guests/{id}` — owner manages share codes.
- `GET /guests/{code}/devices` · `POST /guests/{code}/command` — guest, code-authed.

## 5. Known limitations

- Automations and time triggers run only while the app is **foregrounded**.
  Background/reliable scheduling needs a server-side scheduler.
- Remote **push delivery** needs FCM (Android) / APNs (iOS) credentials; the
  plumbing is in place, the credentials are not.
- Energy **cost** needs a metering smart plug that reports `power`.
- Firmware crypto is **untested on hardware**.

## Run

```
# backend
cd cloud-backend && pip install -r requirements.txt
uvicorn app.main:app --host 0.0.0.0 --port 8000

# admin panel
cd admin-panel && npm install && npm test && npm start

# phone app
cd phone-app && npm install && npx expo start
```

Point the app's Settings → backend URL at your machine's LAN IP for a physical phone.
