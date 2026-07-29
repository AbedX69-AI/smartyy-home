/**
 * Live events from cloud-backend's /ws/app websocket
 * (telemetry pushes + command_queued events).
 */
import { getBaseUrl } from './client';
import { swallow } from '../lib/errors';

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
    const url = getBaseUrl().replace(/^http/, 'ws') + '/ws/app';
    try {
        socket = new WebSocket(url);
    } catch {
        scheduleReconnect();
        return;
    }

    socket.onopen = () => emit({ type: '_ws', up: true });
    socket.onclose = () => {
        emit({ type: '_ws', up: false });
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
