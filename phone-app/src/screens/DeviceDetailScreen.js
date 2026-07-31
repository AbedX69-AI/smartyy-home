/** Single device: controls (per type), rename/re-room, telemetry history,
 *  OTA check + update trigger. */
import React, { useEffect, useState, useCallback } from 'react';
import {
    View,
    Text,
    ScrollView,
    TouchableOpacity,
    TextInput,
    StyleSheet,
    Alert,
} from 'react-native';
import Slider from './parts/Slider';
import { C, card, btn, btnPrimary, btnText, input } from '../theme';
import { useApp } from '../state/AppState';
import { BRIGHTNESS_MAX, brightnessParams, clampBrightness } from '../lib/commands';

/** Which command buttons each device type gets. */
const CONTROLS = {
    smart_light: [
        ['On', 'ON'],
        ['Off', 'OFF'],
        ['Toggle', 'TOGGLE'],
    ],
    smart_socket: [
        ['On', 'ON'],
        ['Off', 'OFF'],
        ['Toggle', 'TOGGLE'],
    ],
    garage: [
        // Plain OPEN/CLOSE/STOP in v2 — the code is scoped by device type, so
        // the GARAGE_ prefix that v1 needed is gone.
        ['Open', 'OPEN'],
        ['Stop', 'STOP'],
        ['Close', 'CLOSE'],
    ],
    sensor_node: [
        ['Ping', 'PING'],
        ['Identify', 'IDENTIFY'],
    ],
    _default: [
        ['On', 'ON'],
        ['Off', 'OFF'],
        ['Ping', 'PING'],
        ['Identify', 'IDENTIFY'],
    ],
};

export default function DeviceDetailScreen({ route, navigation }) {
    const { uid } = route.params;
    const { api, telemetry, refreshDevices } = useApp();
    const [dev, setDev] = useState(null);
    const [history, setHistory] = useState([]);
    const [level, setLevel] = useState(128);
    const [msg, setMsg] = useState('');
    const [editName, setEditName] = useState('');
    const [editRoom, setEditRoom] = useState('');
    const [ota, setOta] = useState(null);

    const load = useCallback(async () => {
        try {
            const d = await api.getDevice(uid);
            setDev(d);
            setEditName(d.name);
            setEditRoom(d.room);
            setHistory(await api.telemetry(uid, null, 20));
        } catch (e) {
            setMsg(e.message);
        }
    }, [uid]);

    useEffect(() => {
        load();
    }, [load]);

    async function cmd(c, params = {}) {
        setMsg('');
        try {
            const r = await api.sendCommand(uid, c, params);
            setMsg(`${c} queued (${r.pending} pending — device pulls on next poll)`);
        } catch (e) {
            setMsg(e.message);
        }
    }

    async function saveMeta() {
        try {
            await api.patchDevice(uid, { name: editName, room: editRoom });
            setMsg('Saved');
            refreshDevices();
            load();
        } catch (e) {
            setMsg(e.message);
        }
    }

    async function checkOta() {
        setOta(null);
        try {
            const man = await api.otaManifest(dev.device_type);
            setOta(man);
        } catch {
            setOta({ none: true });
        }
    }

    function triggerOta() {
        Alert.alert(
            'Start OTA update?',
            `Queue firmware ${ota.version} for ${dev.name}? The device fetches ` +
                `${ota.file} from the OTA server on its next poll.`,
            [
                { text: 'Cancel', style: 'cancel' },
                {
                    text: 'Update',
                    onPress: () => cmd('OTA_UPDATE', { version: ota.version, file: ota.file }),
                },
            ],
        );
    }

    if (!dev) {
        return (
            <View style={s.wrap}>
                <Text style={{ color: C.mute }}>{msg || 'Loading…'}</Text>
            </View>
        );
    }

    const live = telemetry[uid];
    const buttons = CONTROLS[dev.device_type] || CONTROLS._default;
    const dimmable = dev.device_type === 'smart_light';

    return (
        <ScrollView style={s.wrap} contentContainerStyle={{ paddingBottom: 40 }}>
            <TouchableOpacity onPress={() => navigation.goBack()}>
                <Text style={s.back}>← Devices</Text>
            </TouchableOpacity>
            <Text style={s.h1}>{dev.name}</Text>
            <Text style={s.subline}>
                {dev.device_type} · {dev.room || 'no room'} · fw {dev.fw_version} ·{' '}
                <Text style={{ color: dev.online ? C.teal : C.pink }}>
                    {dev.online ? 'online' : 'offline'}
                </Text>
            </Text>

            {/* controls */}
            <View style={[card, { marginTop: 14 }]}>
                <Text style={s.cardTitle}>Controls</Text>
                <View style={s.btnRow}>
                    {buttons.map(([label, c]) => (
                        <TouchableOpacity key={c} style={[btn, s.cmdBtn]} onPress={() => cmd(c)}>
                            <Text style={btnText}>{label}</Text>
                        </TouchableOpacity>
                    ))}
                </View>
                {dimmable && (
                    <View style={{ marginTop: 14 }}>
                        <Text style={s.dimLabel}>Brightness: {clampBrightness(level)}%</Text>
                        <Slider value={level} min={0} max={BRIGHTNESS_MAX} onChange={setLevel} />
                        <TouchableOpacity
                            style={[btnPrimary, { marginTop: 10 }]}
                            onPress={() => cmd('SET_BRIGHTNESS', brightnessParams(level))}
                        >
                            <Text style={btnText}>Set level</Text>
                        </TouchableOpacity>
                    </View>
                )}
                {msg ? <Text style={s.msg}>{msg}</Text> : null}
            </View>

            {/* live + history */}
            <View style={[card, { marginTop: 14 }]}>
                <Text style={s.cardTitle}>Telemetry</Text>
                {live ? (
                    <Text style={{ color: C.gold, marginBottom: 8 }}>
                        live:{' '}
                        {Object.entries(live)
                            .filter(([k]) => k !== '_ts')
                            .map(([k, v]) => `${k} ${typeof v === 'number' ? v.toFixed(1) : v}`)
                            .join(' · ')}
                    </Text>
                ) : (
                    <Text style={{ color: C.mute, marginBottom: 8 }}>
                        no live data this session
                    </Text>
                )}
                {history.length === 0 ? (
                    <Text style={{ color: C.mute }}>no stored history</Text>
                ) : (
                    history.map((h, i) => (
                        <Text key={i} style={s.histRow}>
                            {h.ts.slice(11, 19)} {h.metric} = {h.value}
                        </Text>
                    ))
                )}
            </View>

            {/* OTA */}
            <View style={[card, { marginTop: 14 }]}>
                <Text style={s.cardTitle}>Firmware / OTA</Text>
                <TouchableOpacity style={btn} onPress={checkOta}>
                    <Text style={btnText}>Check for update</Text>
                </TouchableOpacity>
                {ota &&
                    (ota.none ? (
                        <Text style={{ color: C.mute, marginTop: 8 }}>
                            No firmware published for “{dev.device_type}”.
                        </Text>
                    ) : (
                        <View style={{ marginTop: 10, gap: 8 }}>
                            <Text style={{ color: C.dim }}>
                                Latest:{' '}
                                <Text style={{ color: C.teal, fontWeight: '700' }}>
                                    {ota.version}
                                </Text>
                                {'  '}(installed: {dev.fw_version}, min compatible{' '}
                                {ota.min_compatible})
                            </Text>
                            <TouchableOpacity style={btnPrimary} onPress={triggerOta}>
                                <Text style={btnText}>Update to {ota.version}</Text>
                            </TouchableOpacity>
                        </View>
                    ))}
            </View>

            {/* meta */}
            <View style={[card, { marginTop: 14, gap: 8 }]}>
                <Text style={s.cardTitle}>Settings</Text>
                <TextInput
                    style={input}
                    value={editName}
                    onChangeText={setEditName}
                    placeholder="name"
                    placeholderTextColor={C.mute}
                />
                <TextInput
                    style={input}
                    value={editRoom}
                    onChangeText={setEditRoom}
                    placeholder="room"
                    placeholderTextColor={C.mute}
                />
                <TouchableOpacity style={btn} onPress={saveMeta}>
                    <Text style={btnText}>Save</Text>
                </TouchableOpacity>
                <Text style={{ color: C.mute, fontSize: 11 }}>uid: {dev.uid}</Text>
            </View>
        </ScrollView>
    );
}

const s = StyleSheet.create({
    wrap: { flex: 1, backgroundColor: C.bg, padding: 16, paddingTop: 54 },
    back: { color: C.blue, marginBottom: 10, fontSize: 15 },
    h1: { color: C.txt, fontSize: 24, fontWeight: '800' },
    subline: { color: C.mute, fontSize: 13, marginTop: 4 },
    cardTitle: {
        color: C.mute,
        fontSize: 12,
        letterSpacing: 1.5,
        textTransform: 'uppercase',
        marginBottom: 10,
    },
    btnRow: { flexDirection: 'row', flexWrap: 'wrap', gap: 8 },
    cmdBtn: { minWidth: 90 },
    dimLabel: { color: C.dim, fontSize: 13, marginBottom: 6 },
    msg: { color: C.teal, fontSize: 12, marginTop: 10 },
    histRow: { color: C.dim, fontSize: 12, fontVariant: ['tabular-nums'], marginBottom: 2 },
});
