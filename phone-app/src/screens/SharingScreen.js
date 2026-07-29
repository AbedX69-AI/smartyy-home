/** Guest access — owner mints time-limited, device-scoped share codes and can
 *  revoke them. A guest uses the code to control only the chosen devices. */
import React, { useEffect, useState, useCallback } from 'react';
import {
    View,
    Text,
    ScrollView,
    TextInput,
    TouchableOpacity,
    Share,
    StyleSheet,
} from 'react-native';
import { C, card, btn, btnPrimary, btnText, input } from '../theme';
import { useApp } from '../state/AppState';
import { swallow } from '../lib/errors';

const HOUR_OPTS = [2, 8, 24, 72];

export default function SharingScreen({ navigation }) {
    const { devices, api } = useApp();
    const [grants, setGrants] = useState([]);
    const [picked, setPicked] = useState([]);
    const [label, setLabel] = useState('');
    const [hours, setHours] = useState(24);
    const [err, setErr] = useState('');
    const [busy, setBusy] = useState(false);

    const load = useCallback(async () => {
        try {
            setGrants(await api.listGuests());
        } catch (e) {
            swallow(e, 'SharingScreen');
        }
    }, [api]);
    useEffect(() => {
        load();
    }, [load]);

    const toggle = (uid) =>
        setPicked((p) => (p.includes(uid) ? p.filter((u) => u !== uid) : [...p, uid]));

    const create = async () => {
        setErr('');
        if (!picked.length) {
            setErr('Pick at least one device');
            return;
        }
        setBusy(true);
        try {
            await api.createGuest(label.trim(), picked, hours);
            setPicked([]);
            setLabel('');
            await load();
        } catch (e) {
            setErr(e.message);
        }
        setBusy(false);
    };

    const revoke = async (id) => {
        try {
            await api.revokeGuest(id);
            await load();
        } catch (e) {
            swallow(e, 'SharingScreen');
        }
    };

    const shareCode = (g) => {
        const names = g.device_uids
            .map((u) => devices.find((d) => d.uid === u)?.name || u)
            .join(', ');
        Share.share({
            message: `Smartyy Home guest access\nCode: ${g.code}\nControls: ${names}\nExpires: ${new Date(g.expires_at).toLocaleString()}`,
        }).catch(() => {});
    };

    return (
        <ScrollView
            style={s.wrap}
            contentContainerStyle={{ padding: 16, paddingTop: 54, paddingBottom: 40 }}
        >
            <View style={s.top}>
                <TouchableOpacity onPress={() => navigation.goBack()} style={{ paddingRight: 6 }}>
                    <Text style={{ color: C.dim, fontSize: 22 }}>‹</Text>
                </TouchableOpacity>
                <Text style={s.h1}>Guest access</Text>
            </View>

            <View style={[card, { gap: 10, marginBottom: 16 }]}>
                <Text style={s.lbl}>New share code</Text>
                <TextInput
                    style={input}
                    placeholder="Label (e.g. Dog sitter)"
                    placeholderTextColor={C.mute}
                    value={label}
                    onChangeText={setLabel}
                />

                <Text style={s.sub}>Devices they can control</Text>
                <View style={s.chipRow}>
                    {devices.map((d) => (
                        <TouchableOpacity
                            key={d.uid}
                            onPress={() => toggle(d.uid)}
                            style={[s.chip, picked.includes(d.uid) && s.chipOn]}
                        >
                            <Text style={[s.chipTxt, picked.includes(d.uid) && { color: C.bg }]}>
                                {d.name}
                            </Text>
                        </TouchableOpacity>
                    ))}
                    {devices.length === 0 && <Text style={s.hint}>No devices to share yet.</Text>}
                </View>

                <Text style={s.sub}>Expires after</Text>
                <View style={s.chipRow}>
                    {HOUR_OPTS.map((h) => (
                        <TouchableOpacity
                            key={h}
                            onPress={() => setHours(h)}
                            style={[s.chip, hours === h && s.chipOn]}
                        >
                            <Text style={[s.chipTxt, hours === h && { color: C.bg }]}>
                                {h < 24 ? `${h}h` : `${h / 24}d`}
                            </Text>
                        </TouchableOpacity>
                    ))}
                </View>

                {err ? <Text style={{ color: C.pink, fontSize: 13 }}>{err}</Text> : null}
                <TouchableOpacity style={btnPrimary} disabled={busy} onPress={create}>
                    <Text style={btnText}>{busy ? 'Creating…' : 'Create code'}</Text>
                </TouchableOpacity>
            </View>

            <Text style={s.lbl}>Active codes</Text>
            {grants.length === 0 && <Text style={s.hint}>No active guest codes.</Text>}
            {grants.map((g) => (
                <View key={g.id} style={[card, { marginTop: 10 }]}>
                    <View style={{ flexDirection: 'row', alignItems: 'center' }}>
                        <View style={{ flex: 1 }}>
                            <Text style={s.code}>{g.code}</Text>
                            <Text style={s.meta}>
                                {g.label ? g.label + ' · ' : ''}
                                {g.device_uids.length} device{g.device_uids.length === 1 ? '' : 's'}{' '}
                                · until {new Date(g.expires_at).toLocaleDateString()}
                            </Text>
                        </View>
                        <TouchableOpacity
                            style={[btn, { paddingVertical: 6 }]}
                            onPress={() => shareCode(g)}
                        >
                            <Text style={btnText}>Share</Text>
                        </TouchableOpacity>
                    </View>
                    <TouchableOpacity onPress={() => revoke(g.id)} style={{ marginTop: 8 }}>
                        <Text style={{ color: C.pink, fontSize: 13 }}>Revoke</Text>
                    </TouchableOpacity>
                </View>
            ))}
        </ScrollView>
    );
}

const s = StyleSheet.create({
    wrap: { flex: 1, backgroundColor: C.bg },
    top: { flexDirection: 'row', alignItems: 'center', marginBottom: 14 },
    h1: { color: C.txt, fontSize: 26, fontWeight: '800' },
    lbl: { color: C.mute, fontSize: 12, letterSpacing: 1.5, textTransform: 'uppercase' },
    sub: { color: C.dim, fontSize: 13, fontWeight: '700', marginTop: 2 },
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
    code: { color: C.teal, fontSize: 20, fontWeight: '800', letterSpacing: 1 },
    meta: { color: C.mute, fontSize: 12, marginTop: 3 },
});
