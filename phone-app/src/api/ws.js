/**
 * Live events from cloud-backend's /ws/app websocket
 * (telemetry pushes + command_queued events).
 */
import { getBaseUrl, getToken } from './client';
import { swallow } from '../lib/errors';

/** Server closes with this when the token is missing, expired or bogus. */
const WS_POLICY_VIOLATION = 1008;

let socket = null;
let listeners = [];
let reconnectTimer = null;

export function onEvent(cb) {
    listeners.push(cb);
    return () => {
        listeners = listeners.filter((l) => l !== cb);
    };
}

function emit(msg) {
    listeners.forEach((l) => {
        try {
            l(msg);
        } catch {
            /* listener error */
        }
    });
}

export function connectWs() {
    disconnectWs();

    // The socket is authenticated now. A WebSocket handshake cannot carry an
    // Authorization header from React Native or a browser, so the JWT goes in
    // the query string — the usual workaround, and the reason this must be
    // wss:// against a real deployment or the token lands in proxy logs.
    const token = getToken();
    if (!token) {
        emit({ type: '_ws', up: false });
        return;
    }

    const url = getBaseUrl().replace(/^http/, 'ws') + '/ws/app?token=' + encodeURIComponent(token);
    try {
        socket = new WebSocket(url);
    } catch {
        scheduleReconnect();
        return;
    }

    socket.onopen = () => emit({ type: '_ws', up: true });
    socket.onclose = (ev) => {
        emit({ type: '_ws', up: false });
        // Retrying a rejected token every 5s just burns battery: it cannot
        // start working on its own. AppState reconnects when auth changes.
        if (ev && ev.code === WS_POLICY_VIOLATION) {
            return;
        }
        scheduleReconnect();
    };
    socket.onerror = () => {
        /* onclose follows */
    };
    socket.onmessage = (ev) => {
        try {
            emit(JSON.parse(ev.data));
        } catch {
            /* non-JSON frame */
        }
    };
}

function scheduleReconnect() {
    clearTimeout(reconnectTimer);
    reconnectTimer = setTimeout(connectWs, 5000);
}

export function disconnectWs() {
    clearTimeout(reconnectTimer);
    if (socket) {
        try {
            socket.close();
        } catch (e) {
            swallow(e, 'ws');
        }
        socket = null;
    }
}
