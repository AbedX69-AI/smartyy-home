/**
 * Global app state: auth session, device list, live telemetry, scenes.
 * One context keeps the POC simple; split if it grows.
 */
import React, { createContext, useContext, useEffect, useState, useCallback, useRef } from 'react';
import { AppState as RNAppState } from 'react-native';
import AsyncStorage from '@react-native-async-storage/async-storage';
import * as LocalAuthentication from 'expo-local-authentication';
import * as api from '../api/client';
import { connectWs, disconnectWs, onEvent } from '../api/ws';
import { registerForPush, localNotify } from '../push/notifications';
import { circadianLevel } from '../lib/circadian';
import { brightnessParams } from '../lib/commands';
import { swallow } from '../lib/errors';

const Ctx = createContext(null);
export const useApp = () => useContext(Ctx);

/** Built-in scene presets; users can add their own (persisted locally).
 * NOTE: scenes are client-side — cloud-backend has no scene storage, the
 * app just fans out the command list. */
const DEFAULT_SCENES = [
    {
        id: 'all-on',
        name: 'All on',
        icon: '💡',
        cmds: [
            { match: 'smart_light', cmd: 'ON' },
            { match: 'smart_socket', cmd: 'ON' },
        ],
    },
    { id: 'all-off', name: 'All off', icon: '⏻', cmds: [{ match: '*', cmd: 'OFF' }] },
    {
        id: 'goodnight',
        name: 'Goodnight',
        icon: '🌙',
        cmds: [
            { match: 'smart_light', cmd: 'OFF' },
            { match: 'garage', cmd: 'CLOSE' },
        ],
    },
    {
        id: 'movie',
        name: 'Movie',
        icon: '🎬',
        cmds: [{ match: 'smart_light', cmd: 'SET_BRIGHTNESS', params: { brightness: 16 } }],
    },
];

export function AppProvider({ children }) {
    const [booted, setBooted] = useState(false);
    const [user, setUser] = useState(null);
    const [devices, setDevices] = useState([]);
    const [telemetry, setTelemetry] = useState({}); // uid -> {metric: value}
    const [wsUp, setWsUp] = useState(false);
    const [scenes, setScenes] = useState(DEFAULT_SCENES);
    const [favorites, setFavorites] = useState([]); // array of device uids
    const [biometricEnabled, setBiometricEnabled] = useState(false);
    const [locked, setLocked] = useState(false); // app-lock gate
    const [automations, setAutomations] = useState([]);
    const [circadianEnabled, setCircadianEnabled] = useState(false);
    const [vacationEnabled, setVacationEnabled] = useState(false);
    const [activity, setActivity] = useState([]); // recent app-observed events
    const [rate, setRate] = useState(0.3); // electricity price per kWh
    const seenOffline = useRef({});
    const lastCirc = useRef(null); // last circadian level pushed (avoid resends)
    const lastFired = useRef({}); // automation id -> last fire ts (debounce)
    const condState = useRef({}); // automation id -> last condition result (edge detect)
    const appStatePrev = useRef(RNAppState.currentState);

    /* Device types that respond to a generic ON/OFF (excludes sensors, garage). */
    const CONTROLLABLE = ['smart_light', 'smart_socket'];

    /* ── boot: restore session ── */
    useEffect(() => {
        (async () => {
            await api.loadConfig();
            try {
                const saved = await AsyncStorage.getItem('smartyy_scenes');
                if (saved) setScenes(JSON.parse(saved));
                const favs = await AsyncStorage.getItem('smartyy_favs');
                if (favs) setFavorites(JSON.parse(favs));
                const bio = await AsyncStorage.getItem('smartyy_biometric');
                if (bio === '1') {
                    setBiometricEnabled(true);
                    setLocked(true);
                }
                const autos = await AsyncStorage.getItem('smartyy_automations');
                if (autos) setAutomations(JSON.parse(autos));
                const circ = await AsyncStorage.getItem('smartyy_circadian');
                if (circ === '1') setCircadianEnabled(true);
                const vac = await AsyncStorage.getItem('smartyy_vacation');
                if (vac === '1') setVacationEnabled(true);
                const act = await AsyncStorage.getItem('smartyy_activity');
                if (act) setActivity(JSON.parse(act));
                const rt = await AsyncStorage.getItem('smartyy_rate');
                if (rt) setRate(parseFloat(rt) || 0.3);
            } catch (e) {
                swallow(e, 'AppState');
            }
            if (api.getToken()) {
                try {
                    const u = await api.me();
                    setUser(u);
                } catch {
                    await api.setToken(null);
                }
            }
            setBooted(true);
        })();
    }, []);

    /* ── websocket lifecycle follows auth ── */
    useEffect(() => {
        if (!user) {
            disconnectWs();
            return;
        }
        connectWs();
        registerForPush();
        const off = onEvent((msg) => {
            if (msg.type === '_ws') {
                setWsUp(msg.up);
                // Connectivity restored → replay any commands queued while offline.
                if (msg.up) {
                    api.flushQueue()
                        .then((n) => {
                            if (n > 0) {
                                refreshDevices().catch(() => {});
                                localNotify(
                                    'Back online',
                                    `Sent ${n} queued command${n === 1 ? '' : 's'}`,
                                );
                                pushActivity(
                                    `Back online — sent ${n} queued command${n === 1 ? '' : 's'}`,
                                );
                            }
                        })
                        .catch(() => {});
                }
            }
            if (msg.type === 'telemetry') {
                setTelemetry((prev) => ({
                    ...prev,
                    [msg.uid]: { ...(prev[msg.uid] || {}), ...msg.readings, _ts: msg.ts },
                }));
            }
        });
        return () => {
            off();
            disconnectWs();
        };
    }, [user]);

    /* Append an app-observed event to the activity feed (capped, persisted). */
    const pushActivity = useCallback((text) => {
        setActivity((prev) => {
            const next = [{ ts: Date.now(), text }, ...prev].slice(0, 40);
            AsyncStorage.setItem('smartyy_activity', JSON.stringify(next)).catch(() => {});
            return next;
        });
    }, []);

    /* ── actions ── */
    const refreshDevices = useCallback(async () => {
        const list = await api.listDevices();
        // foreground alert when a device drops offline (push stub uses local notif)
        list.forEach((d) => {
            if (seenOffline.current[d.uid] === false && !d.online) {
                localNotify('Device offline', `${d.name} stopped responding`);
                pushActivity(`${d.name} went offline`);
            }
            seenOffline.current[d.uid] = !d.online ? true : false;
        });
        setDevices(list);
        return list;
    }, [pushActivity]);

    const signIn = useCallback(async (email, password, isRegister) => {
        const r = isRegister
            ? await api.register(email, password)
            : await api.login(email, password);
        await api.setToken(r.access_token);
        setUser(await api.me());
        setLocked(false); // explicit credential login counts as authentication
    }, []);

    const signOut = useCallback(async () => {
        await api.setToken(null);
        setUser(null);
        setDevices([]);
    }, []);

    const runScene = useCallback(
        async (scene) => {
            const results = [];
            for (const step of scene.cmds) {
                const targets = devices.filter(
                    (d) =>
                        step.match === '*' ||
                        d.device_type === step.match ||
                        (step.room && d.room === step.room),
                );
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
        },
        [devices],
    );

    const saveScenes = useCallback(async (next) => {
        setScenes(next);
        await AsyncStorage.setItem('smartyy_scenes', JSON.stringify(next));
    }, []);

    /* ── favorites ── */
    const toggleFavorite = useCallback(async (uid) => {
        setFavorites((prev) => {
            const next = prev.includes(uid) ? prev.filter((u) => u !== uid) : [...prev, uid];
            AsyncStorage.setItem('smartyy_favs', JSON.stringify(next)).catch(() => {});
            return next;
        });
    }, []);
    const isFavorite = useCallback((uid) => favorites.includes(uid), [favorites]);

    /* ── group / room control ── */
    const controlDevices = useCallback(
        async (list, cmd, params = {}) => {
            const done = [];
            for (const d of list) {
                try {
                    await api.sendCommand(d.uid, cmd, params);
                    done.push(d.uid);
                } catch {
                    /* skip unreachable device */
                }
            }
            try {
                await refreshDevices();
            } catch (e) {
                swallow(e, 'AppState');
            }
            return done;
        },
        [refreshDevices],
    );

    const controlRoom = useCallback(
        (roomName, cmd) => {
            const list = devices.filter(
                (d) =>
                    (d.room || 'Unassigned') === roomName && CONTROLLABLE.includes(d.device_type),
            );
            return controlDevices(list, cmd);
        },
        [devices, controlDevices],
    );

    const controlAll = useCallback(
        (cmd) =>
            controlDevices(
                devices.filter((d) => CONTROLLABLE.includes(d.device_type)),
                cmd,
            ),
        [devices, controlDevices],
    );

    /* Rooms summary for the dashboard: [{ name, devices, online, controllable }] */
    const rooms = React.useMemo(() => {
        const map = {};
        devices.forEach((d) => {
            const r = d.room || 'Unassigned';
            (map[r] = map[r] || []).push(d);
        });
        return Object.entries(map)
            .map(([name, list]) => ({
                name,
                devices: list,
                total: list.length,
                online: list.filter((d) => d.online).length,
                controllable: list.filter((d) => CONTROLLABLE.includes(d.device_type)).length,
            }))
            .sort((a, b) => a.name.localeCompare(b.name));
    }, [devices]);

    /* ── biometric app-lock ── */
    const unlock = useCallback(async () => {
        try {
            const capable =
                (await LocalAuthentication.hasHardwareAsync()) &&
                (await LocalAuthentication.isEnrolledAsync());
            if (!capable) {
                setLocked(false);
                return true;
            } // no biometrics → don't lock out
            const r = await LocalAuthentication.authenticateAsync({
                promptMessage: 'Unlock Smartyy Home',
                fallbackLabel: 'Use passcode',
            });
            if (r.success) {
                setLocked(false);
                return true;
            }
            return false;
        } catch {
            setLocked(false);
            return true;
        }
    }, []);

    const enableBiometric = useCallback(async (on) => {
        setBiometricEnabled(on);
        await AsyncStorage.setItem('smartyy_biometric', on ? '1' : '0');
    }, []);

    // Re-lock on real background→active transitions (not the brief 'inactive' that
    // the Face ID sheet itself causes — that would loop), and flush the queue on resume.
    useEffect(() => {
        const sub = RNAppState.addEventListener('change', (st) => {
            const prev = appStatePrev.current;
            appStatePrev.current = st;
            if (st === 'active' && prev === 'background') {
                if (biometricEnabled) setLocked(true);
                api.flushQueue()
                    .then((n) => {
                        if (n > 0) refreshDevices().catch(() => {});
                    })
                    .catch(() => {});
            }
        });
        return () => sub.remove();
    }, [biometricEnabled, refreshDevices]);

    /* ── automations ── */
    const saveAutomations = useCallback(async (next) => {
        setAutomations(next);
        await AsyncStorage.setItem('smartyy_automations', JSON.stringify(next));
    }, []);

    const runAutomationAction = useCallback(
        async (action) => {
            if (!action) return;
            if (action.type === 'scene') {
                const sc = scenes.find((s) => s.id === action.sceneId);
                if (sc) await runScene(sc);
            } else if (action.type === 'command') {
                if (action.room) await controlRoom(action.room, action.cmd);
                else if (action.deviceType)
                    await controlDevices(
                        devices.filter((d) => d.device_type === action.deviceType),
                        action.cmd,
                    );
                else if (action.uid) {
                    try {
                        await api.sendCommand(action.uid, action.cmd, action.params || {});
                    } catch (e) {
                        swallow(e, 'AppState');
                    }
                }
            }
        },
        [scenes, runScene, controlRoom, controlDevices, devices],
    );

    const fireAuto = useCallback(
        async (a) => {
            const now = Date.now();
            if (lastFired.current[a.id] && now - lastFired.current[a.id] < 60000) return; // debounce
            lastFired.current[a.id] = now;
            await runAutomationAction(a.action);
            localNotify('Automation', `“${a.name}” ran`);
            pushActivity(`Automation “${a.name}” ran`);
        },
        [runAutomationAction, pushActivity],
    );

    // Condition triggers (telemetry thresholds + device-offline), edge-triggered:
    // fire once when the condition becomes true, re-arm when it goes false again.
    useEffect(() => {
        const seen = {};
        automations
            .filter((a) => a.enabled)
            .forEach((a) => {
                const t = a.trigger || {};
                let active = false;
                if (t.type === 'telemetry_above' || t.type === 'telemetry_below') {
                    const tel = telemetry[t.uid];
                    if (tel && typeof tel[t.metric] === 'number') {
                        active =
                            t.type === 'telemetry_above'
                                ? tel[t.metric] > t.value
                                : tel[t.metric] < t.value;
                    }
                } else if (t.type === 'device_offline') {
                    const d = devices.find((x) => x.uid === t.uid);
                    active = Boolean(d && !d.online);
                } else {
                    return; // time triggers handled separately
                }
                seen[a.id] = active;
                if (active && !condState.current[a.id]) fireAuto(a); // rising edge only
            });
        condState.current = seen;
    }, [telemetry, devices, automations, fireAuto]);

    // Time triggers (evaluated while the app is foregrounded).
    useEffect(() => {
        const iv = setInterval(() => {
            const n = new Date();
            const hhmm = `${String(n.getHours()).padStart(2, '0')}:${String(n.getMinutes()).padStart(2, '0')}`;
            automations
                .filter((a) => a.enabled && a.trigger?.type === 'time' && a.trigger.at === hhmm)
                .forEach(fireAuto);
        }, 30000);
        return () => clearInterval(iv);
    }, [automations, fireAuto]);

    /* ── circadian lighting ── */
    const setCircadian = useCallback(async (on) => {
        setCircadianEnabled(on);
        lastCirc.current = null; // force a fresh push next tick
        await AsyncStorage.setItem('smartyy_circadian', on ? '1' : '0');
    }, []);

    // While enabled, nudge every smart light toward the time-of-day level. Only
    // sends when the target level changes, so it won't spam the command queue.
    useEffect(() => {
        if (!circadianEnabled) {
            lastCirc.current = null;
            return;
        }
        const apply = () => {
            const level = circadianLevel(new Date());
            if (level === lastCirc.current) return;
            lastCirc.current = level;
            devices
                .filter((d) => d.device_type === 'smart_light')
                .forEach((d) => {
                    api.sendCommand(d.uid, 'SET_BRIGHTNESS', brightnessParams(level)).catch(
                        () => {},
                    );
                });
        };
        apply();
        const iv = setInterval(apply, 5 * 60 * 1000); // re-evaluate every 5 min
        return () => clearInterval(iv);
    }, [circadianEnabled, devices]);

    /* ── vacation / away mode ── */
    const setVacation = useCallback(async (on) => {
        setVacationEnabled(on);
        await AsyncStorage.setItem('smartyy_vacation', on ? '1' : '0');
    }, []);

    /* ── electricity rate (for energy cost estimates) ── */
    const saveRate = useCallback(async (value) => {
        const v = parseFloat(value);
        const clean = Number.isFinite(v) && v >= 0 ? v : 0.3;
        setRate(clean);
        await AsyncStorage.setItem('smartyy_rate', String(clean));
    }, []);

    // Simulate presence: during evening/overnight hours, randomly flip one light
    // every ~20 min so the home looks occupied while you're away.
    useEffect(() => {
        if (!vacationEnabled) return;
        const tick = () => {
            const h = new Date().getHours();
            if (h >= 7 && h < 18) return; // only overnight/evening
            const lights = devices.filter((d) => d.device_type === 'smart_light');
            if (!lights.length) return;
            const d = lights[Math.floor(Math.random() * lights.length)];
            api.sendCommand(d.uid, Math.random() < 0.55 ? 'ON' : 'OFF', {}).catch(() => {});
        };
        const iv = setInterval(tick, 20 * 60 * 1000);
        return () => clearInterval(iv);
    }, [vacationEnabled, devices]);

    const value = {
        booted,
        user,
        devices,
        telemetry,
        wsUp,
        scenes,
        favorites,
        rooms,
        automations,
        biometricEnabled,
        locked,
        circadianEnabled,
        vacationEnabled,
        activity,
        rate,
        refreshDevices,
        signIn,
        signOut,
        runScene,
        saveScenes,
        toggleFavorite,
        isFavorite,
        controlRoom,
        controlAll,
        controlDevices,
        saveAutomations,
        unlock,
        enableBiometric,
        setCircadian,
        setVacation,
        saveRate,
        CONTROLLABLE,
        api,
    };
    return <Ctx.Provider value={value}>{children}</Ctx.Provider>;
}
