/**
 * Global app state: auth session, device list, live telemetry, scenes.
 * One context keeps the POC simple; split if it grows.
 */
import React, { createContext, useContext, useEffect, useState, useCallback, useRef } from 'react';
import AsyncStorage from '@react-native-async-storage/async-storage';
import * as api from '../api/client';
import { connectWs, disconnectWs, onEvent } from '../api/ws';
import { registerForPush, localNotify } from '../push/notifications';

const Ctx = createContext(null);
export const useApp = () => useContext(Ctx);

/** Built-in scene presets; users can add their own (persisted locally).
 * NOTE: scenes are client-side — cloud-backend has no scene storage, the
 * app just fans out the command list. */
const DEFAULT_SCENES = [
  { id: 'all-on',    name: 'All on',    icon: '💡', cmds: [{ match: 'smart_light', cmd: 'ON' }, { match: 'smart_socket', cmd: 'ON' }] },
  { id: 'all-off',   name: 'All off',   icon: '⏻',  cmds: [{ match: '*', cmd: 'OFF' }] },
  { id: 'goodnight', name: 'Goodnight', icon: '🌙', cmds: [{ match: 'smart_light', cmd: 'OFF' }, { match: 'garage', cmd: 'GARAGE_CLOSE' }] },
  { id: 'movie',     name: 'Movie',     icon: '🎬', cmds: [{ match: 'smart_light', cmd: 'SET_LEVEL', params: { level: 40 } }] },
];

export function AppProvider({ children }) {
  const [booted, setBooted] = useState(false);
  const [user, setUser] = useState(null);
  const [devices, setDevices] = useState([]);
  const [telemetry, setTelemetry] = useState({});   // uid -> {metric: value}
  const [wsUp, setWsUp] = useState(false);
  const [scenes, setScenes] = useState(DEFAULT_SCENES);
  const seenOffline = useRef({});

  /* ── boot: restore session ── */
  useEffect(() => {
    (async () => {
      await api.loadConfig();
      try {
        const saved = await AsyncStorage.getItem('smartyy_scenes');
        if (saved) setScenes(JSON.parse(saved));
      } catch (e) {}
      if (api.getToken()) {
        try {
          const u = await api.me();
          setUser(u);
        } catch (e) {
          await api.setToken(null);
        }
      }
      setBooted(true);
    })();
  }, []);

  /* ── websocket lifecycle follows auth ── */
  useEffect(() => {
    if (!user) { disconnectWs(); return; }
    connectWs();
    registerForPush();
    const off = onEvent((msg) => {
      if (msg.type === '_ws') setWsUp(msg.up);
      if (msg.type === 'telemetry') {
        setTelemetry(prev => ({
          ...prev,
          [msg.uid]: { ...(prev[msg.uid] || {}), ...msg.readings, _ts: msg.ts },
        }));
      }
    });
    return () => { off(); disconnectWs(); };
  }, [user]);

  /* ── actions ── */
  const refreshDevices = useCallback(async () => {
    const list = await api.listDevices();
    // foreground alert when a device drops offline (push stub uses local notif)
    list.forEach(d => {
      if (seenOffline.current[d.uid] === false && !d.online) {
        localNotify('Device offline', `${d.name} stopped responding`);
      }
      seenOffline.current[d.uid] = !d.online ? true : false;
    });
    setDevices(list);
    return list;
  }, []);

  const signIn = useCallback(async (email, password, isRegister) => {
    const r = isRegister ? await api.register(email, password)
                         : await api.login(email, password);
    await api.setToken(r.access_token);
    setUser(await api.me());
  }, []);

  const signOut = useCallback(async () => {
    await api.setToken(null);
    setUser(null);
    setDevices([]);
  }, []);

  const runScene = useCallback(async (scene) => {
    const results = [];
    for (const step of scene.cmds) {
      const targets = devices.filter(d =>
        step.match === '*' || d.device_type === step.match ||
        (step.room && d.room === step.room));
      for (const t of targets) {
        try {
          await api.sendCommand(t.uid, step.cmd, step.params || {});
          results.push(`${step.cmd} → ${t.name}`);
        } catch (e) {
          results.push(`✗ ${t.name}: ${e.message}`);
        }
      }
    }
    return results;
  }, [devices]);

  const saveScenes = useCallback(async (next) => {
    setScenes(next);
    await AsyncStorage.setItem('smartyy_scenes', JSON.stringify(next));
  }, []);

  const value = {
    booted, user, devices, telemetry, wsUp, scenes,
    refreshDevices, signIn, signOut, runScene, saveScenes,
    api,
  };
  return <Ctx.Provider value={value}>{children}</Ctx.Provider>;
}
