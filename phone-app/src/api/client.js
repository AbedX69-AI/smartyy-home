/**
 * REST client for cloud-backend. Every call the app makes maps 1:1 to a
 * route in cloud-backend/app/routers/.
 */
import AsyncStorage from '@react-native-async-storage/async-storage';

export const DEFAULT_API = 'http://localhost:8000';

let baseUrl = DEFAULT_API;
let token = null;

export async function loadConfig() {
  baseUrl = (await AsyncStorage.getItem('smartyy_api')) || DEFAULT_API;
  token = await AsyncStorage.getItem('smartyy_token');
  return { baseUrl, token };
}

export function getBaseUrl() { return baseUrl; }
export function getToken() { return token; }

export async function setBaseUrl(url) {
  baseUrl = url.replace(/\/+$/, '');
  await AsyncStorage.setItem('smartyy_api', baseUrl);
}

export async function setToken(t) {
  token = t;
  if (t) await AsyncStorage.setItem('smartyy_token', t);
  else await AsyncStorage.removeItem('smartyy_token');
}

async function request(method, path, body, form = false) {
  const headers = {};
  if (token) headers.Authorization = `Bearer ${token}`;
  let payload;
  if (form) {
    headers['Content-Type'] = 'application/x-www-form-urlencoded';
    payload = Object.entries(body).map(([k, v]) =>
      `${encodeURIComponent(k)}=${encodeURIComponent(v)}`).join('&');
  } else if (body) {
    headers['Content-Type'] = 'application/json';
    payload = JSON.stringify(body);
  }
  const res = await fetch(baseUrl + path, { method, headers, body: payload });
  let data = null;
  try { data = await res.json(); } catch (e) { /* empty body */ }
  if (!res.ok) {
    const detail = (data && (data.detail || data.error)) || `HTTP ${res.status}`;
    const err = new Error(typeof detail === 'string' ? detail : JSON.stringify(detail));
    err.status = res.status;
    throw err;
  }
  return data;
}

/* ── auth (routers/auth.py) ─────────────────────────────────────────── */
export const register = (email, password) =>
  request('POST', '/auth/register', { email, password });
export const login = (email, password) =>
  request('POST', '/auth/login', { username: email, password }, true);
export const me = () => request('GET', '/auth/me');

/* ── devices (routers/devices.py) ───────────────────────────────────── */
export const listDevices = () => request('GET', '/devices');
export const getDevice = (uid) => request('GET', `/devices/${uid}`);
export const claimDevice = (claim_code, name, room) =>
  request('POST', '/devices/claim', { claim_code, name: name || null, room: room || null });
export const patchDevice = (uid, fields) => request('PATCH', `/devices/${uid}`, fields);
export const sendCommand = (uid, cmd, params = {}) =>
  request('POST', `/devices/${uid}/command`, { cmd, params });

/* ── telemetry (routers/telemetry.py) ───────────────────────────────── */
export const telemetry = (uid, metric, limit = 50) =>
  request('GET', `/devices/${uid}/telemetry?limit=${limit}${metric ? `&metric=${metric}` : ''}`);

/* ── ota (routers/ota.py) ───────────────────────────────────────────── */
export const otaManifest = (deviceType) =>
  request('GET', `/ota/${deviceType}/manifest.json`);

export function healthCheck() {
  return fetch(baseUrl + '/health').then(r => r.json());
}
