# Smartyy Home — phone app (React Native / Expo)

Mobile client for `cloud-backend`. Every screen maps to routes that already
exist in `cloud-backend/app/routers/`.

> **Why React Native?** Assumption made in the work order (single codebase,
> cloud-backend is plain REST+WS so no native SDK is needed). Expo managed
> workflow keeps flash-to-phone friction near zero. Flag if you'd rather have
> Flutter/native and this layer gets rewritten — the API client is one file.

## Features

| feature               | how                                                                                                                                    |
| --------------------- | -------------------------------------------------------------------------------------------------------------------------------------- |
| Login / register      | `/auth/login`, `/auth/register`, session persisted                                                                                     |
| Pairing / onboarding  | claim-code flow → `/devices/claim` (backend URL configurable on first screen)                                                          |
| Device list + control | `/devices` grouped by room; per-type controls (light/socket/garage/sensor) → `/devices/{uid}/command`; brightness slider → `SET_LEVEL` |
| Rooms                 | devices grouped by their `room` field; editable per device                                                                             |
| Scenes                | client-side presets + user scenes (AsyncStorage) fanning commands out; **note: server has no scene storage**                           |
| Live telemetry        | `/ws/app` websocket → live values on list + detail screens                                                                             |
| OTA trigger           | `/ota/{type}/manifest.json` check + queues `OTA_UPDATE` command with version/file params                                               |
| Push notifications    | **STUBBED** — see below                                                                                                                |

## Run it

```bash
cd phone-app
npm install
npm run check        # Babel parse-check of all sources (no device needed)
npx expo start       # then scan the QR with Expo Go
```

Backend must be reachable from the phone — start it with
`uvicorn app.main:app --host 0.0.0.0` and set the app's backend URL to
`http://<your-computer-LAN-IP>:8000` on the login screen.

Quick end-to-end: register in the app → provision a device via
http://localhost:8000/docs (`POST /devices/provision`) → claim it in the app
with the returned code → push telemetry with
`python3 ../tests/load/loadgen.py cloud http://localhost:8000 --users 3 --seconds 10`
or a curl with the device headers → watch it go live.

## Push notifications — stubbed integration point ⚠

Remote push needs credentials **only AbedX69 can create**:

- **Android**: Firebase project → `google-services.json` → FCM key in Expo dashboard
- **iOS**: Apple Developer account → APNs key in Expo dashboard

`src/push/notifications.js` already requests permission and fetches the Expo
push token (logged to console). Missing pieces, clearly marked in that file:

1. the credentials above,
2. a `POST /push/register` endpoint in cloud-backend to store tokens,
3. a server-side sender (Expo push API) firing on events.

Local notifications work today with zero credentials (used for device-offline
alerts while the app is foregrounded).

## Structure

```
App.js                      navigation shell (tabs + device stack)
src/theme.js                shared palette (matches the website)
src/api/client.js           REST client — 1:1 with cloud-backend routers
src/api/ws.js               /ws/app websocket with auto-reconnect
src/state/AppState.js       auth/devices/telemetry/scenes context
src/push/notifications.js   push scaffold (STUB boundary documented inside)
src/screens/…               Login, Devices, DeviceDetail, Scenes, Settings
scripts/parse-check.js      `npm run check`
```
