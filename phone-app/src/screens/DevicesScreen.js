/** Device list — grouped by room, live status pills, pull-to-refresh,
 *  claim-new-device (pairing) inline. */
import React, { useEffect, useState, useCallback } from 'react';
import {
    View,
    Text,
    FlatList,
    RefreshControl,
    TouchableOpacity,
    TextInput,
    StyleSheet,
} from 'react-native';
import { C, card, btn, btnPrimary, btnText, input } from '../theme';
import { useApp } from '../state/AppState';
import { swallow } from '../lib/errors';

const TYPE_ICON = {
    smart_light: '💡',
    smart_socket: '🔌',
    sensor_node: '🌡️',
    garage: '🚪',
    controller: '🖥️',
    room_controller: '🎛️',
};

export default function DevicesScreen({ navigation }) {
    const { devices, refreshDevices, telemetry, wsUp, api } = useApp();
    const [refreshing, setRefreshing] = useState(false);
    const [showClaim, setShowClaim] = useState(false);
    const [code, setCode] = useState('');
    const [name, setName] = useState('');
    const [room, setRoom] = useState('');
    const [claimErr, setClaimErr] = useState('');

    const refresh = useCallback(async () => {
        setRefreshing(true);
        try {
            await refreshDevices();
        } catch (e) {
            swallow(e, 'DevicesScreen');
        }
        setRefreshing(false);
    }, [refreshDevices]);

    useEffect(() => {
        refresh();
    }, []);

    async function claim() {
        setClaimErr('');
        if (!code.trim()) {
            setClaimErr('Enter the claim code printed on the device');
            return;
        }
        try {
            await api.claimDevice(code.trim().toUpperCase(), name.trim(), room.trim());
            setCode('');
            setName('');
            setRoom('');
            setShowClaim(false);
            refresh();
        } catch (e) {
            setClaimErr(e.message);
        }
    }

    /* group by room */
    const rooms = {};
    devices.forEach((d) => {
        const r = d.room || 'Unassigned';
        (rooms[r] = rooms[r] || []).push(d);
    });
    const sections = Object.entries(rooms).flatMap(([roomName, list]) => [
        { _header: roomName, uid: 'h-' + roomName },
        ...list,
    ]);

    const renderItem = ({ item }) => {
        if (item._header) return <Text style={s.roomHeader}>{item._header}</Text>;
        const t = telemetry[item.uid];
        return (
            <TouchableOpacity
                style={[card, s.dev]}
                onPress={() => navigation.navigate('DeviceDetail', { uid: item.uid })}
            >
                <View style={s.devTop}>
                    <Text style={s.devIcon}>{TYPE_ICON[item.device_type] || '📦'}</Text>
                    <View style={{ flex: 1 }}>
                        <Text style={s.devName}>{item.name}</Text>
                        <Text style={s.devType}>
                            {item.device_type} · fw {item.fw_version}
                        </Text>
                    </View>
                    <View style={[s.pill, item.online ? s.pillOn : s.pillOff]}>
                        <Text style={[s.pillTxt, { color: item.online ? C.teal : C.pink }]}>
                            {item.online ? 'online' : 'offline'}
                        </Text>
                    </View>
                </View>
                {t ? (
                    <Text style={s.telem}>
                        {Object.entries(t)
                            .filter(([k]) => k !== '_ts')
                            .map(([k, v]) => `${k} ${typeof v === 'number' ? v.toFixed(1) : v}`)
                            .join(' · ')}
                    </Text>
                ) : null}
            </TouchableOpacity>
        );
    };

    return (
        <View style={s.wrap}>
            <View style={s.topRow}>
                <Text style={s.h1}>Devices</Text>
                <Text style={{ color: wsUp ? C.teal : C.mute, fontSize: 12 }}>
                    {wsUp ? '● live' : '○ polling'}
                </Text>
                <TouchableOpacity
                    style={[btn, { paddingVertical: 6 }]}
                    onPress={() => setShowClaim((v) => !v)}
                >
                    <Text style={btnText}>{showClaim ? '✕' : '+ Pair'}</Text>
                </TouchableOpacity>
            </View>

            {showClaim && (
                <View style={[card, { gap: 8, marginBottom: 12 }]}>
                    <Text style={s.claimTitle}>Pair a new device</Text>
                    <Text style={s.claimHint}>
                        Enter the claim code from the device label / provisioning portal.
                    </Text>
                    <TextInput
                        style={input}
                        placeholder="claim code e.g. 3F9A21BC"
                        placeholderTextColor={C.mute}
                        autoCapitalize="characters"
                        value={code}
                        onChangeText={setCode}
                    />
                    <TextInput
                        style={input}
                        placeholder="name (optional)"
                        placeholderTextColor={C.mute}
                        value={name}
                        onChangeText={setName}
                    />
                    <TextInput
                        style={input}
                        placeholder="room (optional)"
                        placeholderTextColor={C.mute}
                        value={room}
                        onChangeText={setRoom}
                    />
                    {claimErr ? (
                        <Text style={{ color: C.pink, fontSize: 13 }}>{claimErr}</Text>
                    ) : null}
                    <TouchableOpacity style={btnPrimary} onPress={claim}>
                        <Text style={btnText}>Claim device</Text>
                    </TouchableOpacity>
                </View>
            )}

            <FlatList
                data={sections}
                keyExtractor={(item) => item.uid}
                renderItem={renderItem}
                refreshControl={
                    <RefreshControl refreshing={refreshing} onRefresh={refresh} tintColor={C.dim} />
                }
                ListEmptyComponent={
                    <Text style={s.empty}>
                        No devices yet — tap “+ Pair” to claim your first one.
                    </Text>
                }
                contentContainerStyle={{ paddingBottom: 30 }}
            />
        </View>
    );
}

const s = StyleSheet.create({
    wrap: { flex: 1, backgroundColor: C.bg, padding: 16, paddingTop: 54 },
    topRow: { flexDirection: 'row', alignItems: 'center', gap: 12, marginBottom: 12 },
    h1: { color: C.txt, fontSize: 26, fontWeight: '800', flex: 1 },
    roomHeader: {
        color: C.mute,
        fontSize: 12,
        letterSpacing: 1.5,
        textTransform: 'uppercase',
        marginTop: 14,
        marginBottom: 8,
    },
    dev: { marginBottom: 10 },
    devTop: { flexDirection: 'row', alignItems: 'center', gap: 12 },
    devIcon: { fontSize: 26 },
    devName: { color: C.txt, fontSize: 16, fontWeight: '700' },
    devType: { color: C.mute, fontSize: 12 },
    pill: { borderRadius: 999, paddingHorizontal: 10, paddingVertical: 4 },
    pillOn: { backgroundColor: 'rgba(25,227,196,0.12)' },
    pillOff: { backgroundColor: 'rgba(255,107,157,0.12)' },
    pillTxt: { fontSize: 11, fontWeight: '700' },
    telem: { color: C.gold, fontSize: 12, marginTop: 8 },
    empty: { color: C.mute, textAlign: 'center', marginTop: 60 },
    claimTitle: { color: C.txt, fontWeight: '700', fontSize: 15 },
    claimHint: { color: C.mute, fontSize: 12 },
});
