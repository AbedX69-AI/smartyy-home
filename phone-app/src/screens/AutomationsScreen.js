/** Automations — client-side rule engine UI.
 *  Trigger (time / telemetry threshold / device offline) → Action (scene or
 *  room command). Rules are evaluated in AppState while the app is running. */
import React, { useState } from 'react';
import {
    View,
    Text,
    ScrollView,
    TextInput,
    TouchableOpacity,
    Switch,
    StyleSheet,
} from 'react-native';
import { C, card, btn, btnPrimary, btnText, input } from '../theme';
import { useApp } from '../state/AppState';
import { circadianLevel } from '../lib/circadian';

const TRIGGERS = [
    { key: 'time', label: '🕒 At a time' },
    { key: 'telemetry_above', label: '🔺 Reading above' },
    { key: 'telemetry_below', label: '🔻 Reading below' },
    { key: 'device_offline', label: '⚠️ Device offline' },
];

function Chip({ active, label, onPress }) {
    return (
        <TouchableOpacity onPress={onPress} style={[s.chip, active && s.chipOn]}>
            <Text style={[s.chipTxt, active && { color: C.bg }]}>{label}</Text>
        </TouchableOpacity>
    );
}

export default function AutomationsScreen() {
    const {
        automations,
        saveAutomations,
        scenes,
        devices,
        rooms,
        circadianEnabled,
        setCircadian,
        vacationEnabled,
        setVacation,
    } = useApp();
    const [adding, setAdding] = useState(false);
    const [name, setName] = useState('');
    const [trig, setTrig] = useState('time');
    const [at, setAt] = useState('19:00');
    const [uid, setUid] = useState('');
    const [metric, setMetric] = useState('temperature');
    const [threshold, setThreshold] = useState('25');
    const [actionType, setActionType] = useState('scene');
    const [sceneId, setSceneId] = useState(scenes[0]?.id || '');
    const [room, setRoom] = useState('');
    const [cmd, setCmd] = useState('ON');
    const [err, setErr] = useState('');

    const reset = () => {
        setName('');
        setTrig('time');
        setAt('19:00');
        setUid('');
        setMetric('temperature');
        setThreshold('25');
        setActionType('scene');
        setSceneId(scenes[0]?.id || '');
        setRoom('');
        setCmd('ON');
        setErr('');
        setAdding(false);
    };

    const add = () => {
        if (!name.trim()) {
            setErr('Give it a name');
            return;
        }
        let trigger;
        if (trig === 'time') trigger = { type: 'time', at };
        else if (trig === 'device_offline') {
            if (!uid) {
                setErr('Pick a device');
                return;
            }
            trigger = { type: 'device_offline', uid };
        } else {
            if (!uid) {
                setErr('Pick a device');
                return;
            }
            trigger = { type: trig, uid, metric, value: parseFloat(threshold) };
        }
        let action;
        if (actionType === 'scene') {
            if (!sceneId) {
                setErr('Pick a scene');
                return;
            }
            action = { type: 'scene', sceneId };
        } else {
            if (!room) {
                setErr('Pick a room');
                return;
            }
            action = { type: 'command', room, cmd };
        }
        const next = [
            ...automations,
            { id: 'a' + Date.now(), name: name.trim(), enabled: true, trigger, action },
        ];
        saveAutomations(next);
        reset();
    };

    const toggle = (id) =>
        saveAutomations(automations.map((a) => (a.id === id ? { ...a, enabled: !a.enabled } : a)));
    const remove = (id) => saveAutomations(automations.filter((a) => a.id !== id));

    const describe = (a) => {
        const t = a.trigger,
            ac = a.action;
        const dn = (u) => devices.find((d) => d.uid === u)?.name || u;
        const when =
            t.type === 'time'
                ? `at ${t.at}`
                : t.type === 'device_offline'
                  ? `${dn(t.uid)} goes offline`
                  : `${dn(t.uid)} ${t.metric} ${t.type === 'telemetry_above' ? '>' : '<'} ${t.value}`;
        const then =
            ac.type === 'scene'
                ? `run “${scenes.find((sc) => sc.id === ac.sceneId)?.name || 'scene'}”`
                : `${ac.room} → ${ac.cmd}`;
        return `When ${when}, ${then}`;
    };

    return (
        <ScrollView
            style={s.wrap}
            contentContainerStyle={{ padding: 16, paddingTop: 54, paddingBottom: 40 }}
        >
            <View style={s.top}>
                <Text style={s.h1}>Automations</Text>
                <TouchableOpacity
                    style={[btn, { paddingVertical: 6 }]}
                    onPress={() => (adding ? reset() : setAdding(true))}
                >
                    <Text style={btnText}>{adding ? '✕' : '+ New'}</Text>
                </TouchableOpacity>
            </View>

            {/* circadian lighting */}
            <View style={[card, { marginBottom: 14 }]}>
                <View style={{ flexDirection: 'row', alignItems: 'center' }}>
                    <View style={{ flex: 1 }}>
                        <Text style={s.name}>🌅 Circadian lighting</Text>
                        <Text style={s.desc}>
                            Lights follow the sun — full midday, warm and dim in the evening.
                        </Text>
                    </View>
                    <Switch
                        value={circadianEnabled}
                        onValueChange={setCircadian}
                        trackColor={{ true: C.teal, false: C.line2 }}
                        thumbColor="#fff"
                    />
                </View>
                {circadianEnabled && (
                    <Text style={[s.desc, { marginTop: 8, color: C.gold }]}>
                        Target now: {Math.round((circadianLevel() / 255) * 100)}% brightness ·
                        applies while the app is open
                    </Text>
                )}
            </View>

            {/* vacation / away mode */}
            <View style={[card, { marginBottom: 14 }]}>
                <View style={{ flexDirection: 'row', alignItems: 'center' }}>
                    <View style={{ flex: 1 }}>
                        <Text style={s.name}>🏝️ Away mode</Text>
                        <Text style={s.desc}>
                            Randomly flips lights in the evening to look occupied while you're out.
                        </Text>
                    </View>
                    <Switch
                        value={vacationEnabled}
                        onValueChange={setVacation}
                        trackColor={{ true: C.teal, false: C.line2 }}
                        thumbColor="#fff"
                    />
                </View>
            </View>

            {adding && (
                <View style={[card, { gap: 10, marginBottom: 14 }]}>
                    <TextInput
                        style={input}
                        placeholder="Automation name"
                        placeholderTextColor={C.mute}
                        value={name}
                        onChangeText={setName}
                    />

                    <Text style={s.lbl}>When…</Text>
                    <View style={s.chipRow}>
                        {TRIGGERS.map((t) => (
                            <Chip
                                key={t.key}
                                label={t.label}
                                active={trig === t.key}
                                onPress={() => setTrig(t.key)}
                            />
                        ))}
                    </View>

                    {trig === 'time' && (
                        <TextInput
                            style={input}
                            placeholder="HH:MM (24h)"
                            placeholderTextColor={C.mute}
                            value={at}
                            onChangeText={setAt}
                        />
                    )}
                    {trig !== 'time' && (
                        <View style={s.chipRow}>
                            {devices.map((d) => (
                                <Chip
                                    key={d.uid}
                                    label={d.name}
                                    active={uid === d.uid}
                                    onPress={() => setUid(d.uid)}
                                />
                            ))}
                            {devices.length === 0 && <Text style={s.hint}>No devices yet.</Text>}
                        </View>
                    )}
                    {(trig === 'telemetry_above' || trig === 'telemetry_below') && (
                        <View style={{ flexDirection: 'row', gap: 8 }}>
                            <TextInput
                                style={[input, { flex: 1 }]}
                                placeholder="metric"
                                placeholderTextColor={C.mute}
                                value={metric}
                                onChangeText={setMetric}
                            />
                            <TextInput
                                style={[input, { width: 90 }]}
                                placeholder="value"
                                placeholderTextColor={C.mute}
                                keyboardType="numeric"
                                value={threshold}
                                onChangeText={setThreshold}
                            />
                        </View>
                    )}

                    <Text style={s.lbl}>Then…</Text>
                    <View style={s.chipRow}>
                        <Chip
                            label="Run a scene"
                            active={actionType === 'scene'}
                            onPress={() => setActionType('scene')}
                        />
                        <Chip
                            label="Control a room"
                            active={actionType === 'command'}
                            onPress={() => setActionType('command')}
                        />
                    </View>
                    {actionType === 'scene' && (
                        <View style={s.chipRow}>
                            {scenes.map((sc) => (
                                <Chip
                                    key={sc.id}
                                    label={`${sc.icon} ${sc.name}`}
                                    active={sceneId === sc.id}
                                    onPress={() => setSceneId(sc.id)}
                                />
                            ))}
                        </View>
                    )}
                    {actionType === 'command' && (
                        <>
                            <View style={s.chipRow}>
                                {rooms.map((r) => (
                                    <Chip
                                        key={r.name}
                                        label={r.name}
                                        active={room === r.name}
                                        onPress={() => setRoom(r.name)}
                                    />
                                ))}
                                {rooms.length === 0 && <Text style={s.hint}>No rooms yet.</Text>}
                            </View>
                            <View style={s.chipRow}>
                                <Chip
                                    label="Turn on"
                                    active={cmd === 'ON'}
                                    onPress={() => setCmd('ON')}
                                />
                                <Chip
                                    label="Turn off"
                                    active={cmd === 'OFF'}
                                    onPress={() => setCmd('OFF')}
                                />
                            </View>
                        </>
                    )}

                    {err ? <Text style={{ color: C.pink, fontSize: 13 }}>{err}</Text> : null}
                    <TouchableOpacity style={btnPrimary} onPress={add}>
                        <Text style={btnText}>Save automation</Text>
                    </TouchableOpacity>
                </View>
            )}

            {automations.length === 0 && !adding && (
                <Text style={s.empty}>
                    No automations yet. Tap “+ New” to create a rule like{'\n'}“at 19:00, run
                    Movie”.
                </Text>
            )}

            {automations.map((a) => (
                <View key={a.id} style={[card, s.row]}>
                    <View style={{ flex: 1 }}>
                        <Text style={s.name}>{a.name}</Text>
                        <Text style={s.desc}>{describe(a)}</Text>
                    </View>
                    <Switch
                        value={a.enabled}
                        onValueChange={() => toggle(a.id)}
                        trackColor={{ true: C.teal, false: C.line2 }}
                        thumbColor="#fff"
                    />
                    <TouchableOpacity onPress={() => remove(a.id)} style={{ paddingLeft: 8 }}>
                        <Text style={{ color: C.mute, fontSize: 18 }}>🗑</Text>
                    </TouchableOpacity>
                </View>
            ))}
        </ScrollView>
    );
}

const s = StyleSheet.create({
    wrap: { flex: 1, backgroundColor: C.bg },
    top: { flexDirection: 'row', alignItems: 'center', marginBottom: 14 },
    h1: { color: C.txt, fontSize: 26, fontWeight: '800', flex: 1 },
    lbl: { color: C.dim, fontSize: 13, fontWeight: '700', marginTop: 4 },
    chipRow: { flexDirection: 'row', flexWrap: 'wrap', gap: 8 },
    chip: {
        borderWidth: 1,
        borderColor: C.line2,
        borderRadius: 999,
        paddingVertical: 7,
        paddingHorizontal: 12,
    },
    chipOn: { backgroundColor: C.teal, borderColor: 'transparent' },
    chipTxt: { color: C.dim, fontSize: 13, fontWeight: '600' },
    hint: { color: C.mute, fontSize: 12 },
    row: { flexDirection: 'row', alignItems: 'center', marginBottom: 10 },
    name: { color: C.txt, fontSize: 16, fontWeight: '700' },
    desc: { color: C.mute, fontSize: 12, marginTop: 3 },
    empty: { color: C.mute, textAlign: 'center', marginTop: 40, lineHeight: 20 },
});
