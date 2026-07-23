/**
 * Live events from cloud-backend's /ws/app websocket
 * (telemetry pushes + command_queued events).
 */
import { getBaseUrl } from './client';

let socket = null;
let listeners = [];
let reconnectTimer = null;

export function onEvent(cb) {
  listeners.push(cb);
  return () => { listeners = listeners.filter(l => l !== cb); };
}

function emit(msg) {
  listeners.forEach(l => { try { l(msg); } catch (e) { /* listener error */ } });
}

export function connectWs() {
  disconnectWs();
  const url = getBaseUrl().replace(/^http/, 'ws') + '/ws/app';
  try { socket = new WebSocket(url); } catch (e) { scheduleReconnect(); return; }

  socket.onopen = () => emit({ type: '_ws', up: true });
  socket.onclose = () => { emit({ type: '_ws', up: false }); scheduleReconnect(); };
  socket.onerror = () => { /* onclose follows */ };
  socket.onmessage = (ev) => {
    try { emit(JSON.parse(ev.data)); } catch (e) { /* non-JSON frame */ }
  };
}

function scheduleReconnect() {
  clearTimeout(reconnectTimer);
  reconnectTimer = setTimeout(connectWs, 5000);
}

export function disconnectWs() {
  clearTimeout(reconnectTimer);
  if (socket) { try { socket.close(); } catch (e) {} socket = null; }
}
