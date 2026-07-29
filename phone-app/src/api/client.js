/**
 * REST client for cloud-backend. Every call the app makes maps 1:1 to a
 * route in cloud-backend/app/routers/.
 */
import AsyncStorage from '@react-native-async-storage/async-storage';
import * as SecureStore from 'expo-secure-store';

export const DEFAULT_API = 'http://localhost:8000';

const TOKEN_KEY = 'smartyy_token';

let baseUrl = DEFAULT_API;
let token = null;

export async function loadConfig() {
    const url = (await AsyncStorage.getItem('smartyy_api')) || DEFAULT_API;

    // Auth token lives in the OS keychain/keystore (encrypted), never AsyncStorage.
    let found = await SecureStore.getItemAsync(TOKEN_KEY);

    // One-time migration: move any legacy plaintext token out of AsyncStorage.
    if (!found) {
        const legacy = await AsyncStorage.getItem(TOKEN_KEY);
        if (legacy) {
            found = legacy;
            await SecureStore.setItemAsync(TOKEN_KEY, legacy);
            await AsyncStorage.removeItem(TOKEN_KEY);
        }
    }

    // Resolve into the module state only once, at the end. Assigning to the
    // shared `token` before each await meant two concurrent loadConfig() calls
    // - which happens if the app re-mounts while the first is still in flight -
    // could interleave and leave the later, staler read as the winner.
    baseUrl = url;
    token = found;
    return { baseUrl, token };
}

export function getBaseUrl() {
    return baseUrl;
}
export function getToken() {
    return token;
}

export async function setBaseUrl(url) {
    baseUrl = url.replace(/\/+$/, '');
    await AsyncStorage.setItem('smartyy_api', baseUrl);
}

export async function setToken(t) {
    token = t;
    if (t) await SecureStore.setItemAsync(TOKEN_KEY, t);
    else await SecureStore.deleteItemAsync(TOKEN_KEY);
}

async function request(method, path, body, form = false) {
    const headers = {};
    if (token) headers.Authorization = `Bearer ${token}`;
    let payload;
    if (form) {
        headers['Content-Type'] = 'application/x-www-form-urlencoded';
        payload = Object.entries(body)
            .map(([k, v]) => `${encodeURIComponent(k)}=${encodeURIComponent(v)}`)
            .join('&');
    } else if (body) {
        headers['Content-Type'] = 'application/json';
        payload = JSON.stringify(body);
    }
    const res = await fetch(baseUrl + path, { method, headers, body: payload });
    let data = null;
    try {
        data = await res.json();
    } catch {
        /* empty body */
    }
    if (!res.ok) {
        const detail = (data && (data.detail || data.error)) || `HTTP ${res.status}`;
        const err = new Error(typeof detail === 'string' ? detail : JSON.stringify(detail));
        err.status = res.status;
        throw err;
    }
    return data;
}

/* ── auth (routers/auth.py) ─────────────────────────────────────────── */
export const register = (email, password) => request('POST', '/auth/register', { email, password });
export const login = (email, password) =>
    request('POST', '/auth/login', { username: email, password }, true);
export const me = () => request('GET', '/auth/me');

/* ── devices (routers/devices.py) ───────────────────────────────────── */
export const listDevices = () => request('GET', '/devices');
export const getDevice = (uid) => request('GET', `/devices/${uid}`);
export const claimDevice = (claim_code, name, room) =>
    request('POST', '/devices/claim', { claim_code, name: name || null, room: room || null });
export const patchDevice = (uid, fields) => request('PATCH', `/devices/${uid}`, fields);

/* ── offline command queue ──────────────────────────────────────────────
 * If a command fails because the phone is offline, we stash it and replay it
 * (in order) once connectivity returns. Network errors surface as a TypeError
 * from fetch; real API errors (4xx/5xx) carry an .status and are NOT queued. */
const QUEUE_KEY = 'smartyy_cmdq';

async function loadQueue() {
    try {
        return JSON.parse(await AsyncStorage.getItem(QUEUE_KEY)) || [];
    } catch {
        return [];
    }
}
async function saveQueue(q) {
    await AsyncStorage.setItem(QUEUE_KEY, JSON.stringify(q));
}
export async function queuedCount() {
    return (await loadQueue()).length;
}

export async function sendCommand(uid, cmd, params = {}) {
    try {
        return await request('POST', `/devices/${uid}/command`, { cmd, params });
    } catch (e) {
        // Only queue genuine connectivity failures, not server rejections.
        if (e.status === undefined) {
            const q = await loadQueue();
            q.push({ uid, cmd, params, ts: Date.now() });
            await saveQueue(q);
            return { queued: true, offline: true };
        }
        throw e;
    }
}

/** Replay queued commands oldest-first. Stops on the first connectivity
 *  failure (keeps remaining for the next attempt). Returns count flushed. */
export async function flushQueue() {
    let q = await loadQueue();
    let sent = 0;
    while (q.length) {
        const item = q[0];
        try {
            await request('POST', `/devices/${item.uid}/command`, {
                cmd: item.cmd,
                params: item.params,
            });
            q = q.slice(1);
            await saveQueue(q);
            sent++;
        } catch (e) {
            if (e.status === undefined) break; // still offline — try again later
            q = q.slice(1); // server rejected — drop it
            await saveQueue(q);
        }
    }
    return sent;
}

/* ── telemetry (routers/telemetry.py) ───────────────────────────────── */
export const telemetry = (uid, metric, limit = 50) =>
    request('GET', `/devices/${uid}/telemetry?limit=${limit}${metric ? `&metric=${metric}` : ''}`);

/* ── ota (routers/ota.py) ───────────────────────────────────────────── */
export const otaManifest = (deviceType) => request('GET', `/ota/${deviceType}/manifest.json`);

/* ── push (routers/push.py) ─────────────────────────────────────────── */
export const registerPushToken = (expo_token, platform) =>
    request('POST', '/push/register', { expo_token, platform });

/* ── guest access (routers/guests.py) ───────────────────────────────── */
export const createGuest = (label, device_uids, hours) =>
    request('POST', '/guests', { label, device_uids, hours });
export const listGuests = () => request('GET', '/guests');
export const revokeGuest = (id) => request('DELETE', `/guests/${id}`);

export function healthCheck() {
    return fetch(baseUrl + '/health').then((r) => r.json());
}
