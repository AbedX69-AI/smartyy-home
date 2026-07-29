/** Room detail — every device in one room, whole-room on/off, per-device quick
 *  toggle and favorite. Reached from the Home dashboard. */
import React, { useState, useCallback } from 'react';
import { View, Text, ScrollView, RefreshControl, TouchableOpacity, StyleSheet } from 'react-native';
import { C, card, btnText } from '../theme';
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

export default function RoomDetailScreen({ route, navigation }) {
    const roomName = route.params?.room || 'Unassigned';
    const {
        devices,
        telemetry,
        refreshDevices,
        controlRoom,
        toggleFavorite,
        isFavorite,
        CONTROLLABLE,
        api,
    } = useApp();
    const [refreshing, setRefreshing] = useState(false);
    const [busy, setBusy] = useState(null);

    const list = devices.filter((d) => (d.room || 'Unassigned') === roomName);

    const refresh = useCallback(async () => {
        setRefreshing(true);
        try {
            await refreshDevices();
        } catch (e) {
            swallow(e, 'RoomDetailScreen');
        }
        setRefreshing(false);
    }, [refreshDevices]);

    const runRoom = async (cmd) => {
        setBusy('room-' + cmd);
        try {
            await controlRoom(roomName, cmd);
        } finally {
            setBusy(null);
        }
    };
    const sendCmd = async (d, cmd) => {
        setBusy(d.uid + cmd);
        try {
            await api.sendCommand(d.uid, cmd, {});
            await refreshDevices();
        } catch (e) {
            swallow(e, 'RoomDetailScreen');
        } finally {
            setBusy(null);
        }
    };

    const controllable = list.filter((d) => CONTROLLABLE.includes(d.device_type)).length;

    return (
        <ScrollView
            style={s.wrap}
            contentContainerStyle={{ padding: 16, paddingTop: 54, paddingBottom: 40 }}
            refreshControl={
                <RefreshControl refreshing={refreshing} onRefresh={refresh} tintColor={C.dim} />
            }
        >
            <View style={s.top}>
                <TouchableOpacity onPress={() => navigation.goBack()} style={s.back}>
                    <Text style={{ color: C.dim, fontSize: 22 }}>‹</Text>
                </TouchableOpacity>
                <Text style={s.h1}>{roomName}</Text>
            </View>
            <Text style={s.sub}>
                {list.filter((d) => d.online).length}/{list.length} online
            </Text>

            {controllable > 0 && (
                <View style={s.roomBtns}>
                    <TouchableOpacity
                        style={[s.big, s.on]}
                        disabled={Boolean(busy)}
                        onPress={() => runRoom('ON')}
                    >
                        <Text style={[btnText, { color: C.gold }]}>☀️ Room on</Text>
                    </TouchableOpacity>
                    <TouchableOpacity
                        style={[s.big, s.off]}
                        disabled={Boolean(busy)}
                        onPress={() => runRoom('OFF')}
                    >
                        <Text style={[btnText, { color: C.blue }]}>🌙 Room off</Text>
                    </TouchableOpacity>
                </View>
            )}

            {list.map((d) => {
                const t = telemetry[d.uid];
                const fav = isFavorite(d.uid);
                const canToggle = CONTROLLABLE.includes(d.device_type);
                return (
                    <View key={d.uid} style={[card, s.dev]}>
                        <TouchableOpacity
                            style={s.devMain}
                            onPress={() => navigation.navigate('DeviceDetail', { uid: d.uid })}
                        >
                            <Text style={s.devIcon}>{TYPE_ICON[d.device_type] || '📦'}</Text>
                            <View style={{ flex: 1 }}>
                                <Text style={s.devName}>{d.name}</Text>
                                <Text style={s.devType}>
                                    {d.device_type}
                                    {t
                                        ? ' · ' +
                                          Object.entries(t)
                                              .filter(([k]) => k !== '_ts')
                                              .map(
                                                  ([k, v]) =>
                                                      `${k} ${typeof v === 'number' ? v.toFixed(1) : v}`,
                                              )
                                              .join(' · ')
                                        : ''}
                                </Text>
                            </View>
                        </TouchableOpacity>
                        <View style={s.devActions}>
                            <View
                                style={[s.dot, { backgroundColor: d.online ? C.teal : C.mute }]}
                            />
                            <TouchableOpacity onPress={() => toggleFavorite(d.uid)} style={s.star}>
                                <Text style={{ fontSize: 18, color: fav ? C.gold : C.mute }}>
                                    {fav ? '★' : '☆'}
                                </Text>
                            </TouchableOpacity>
                            {canToggle && (
                                <>
                                    <TouchableOpacity
                                        style={[s.mini, s.miniOn]}
                                        disabled={busy === d.uid + 'ON'}
                                        onPress={() => sendCmd(d, 'ON')}
                                    >
                                        <Text style={[s.miniTxt, { color: C.gold }]}>On</Text>
                                    </TouchableOpacity>
                                    <TouchableOpacity
                                        style={[s.mini, s.miniOff]}
                                        disabled={busy === d.uid + 'OFF'}
                                        onPress={() => sendCmd(d, 'OFF')}
                                    >
                                        <Text style={[s.miniTxt, { color: C.blue }]}>Off</Text>
                                    </TouchableOpacity>
                                </>
                            )}
                        </View>
                    </View>
                );
            })}
        </ScrollView>
    );
}

const s = StyleSheet.create({
    wrap: { flex: 1, backgroundColor: C.bg },
    top: { flexDirection: 'row', alignItems: 'center', gap: 6 },
    back: { paddingRight: 6 },
    h1: { color: C.txt, fontSize: 26, fontWeight: '800' },
    sub: { color: C.mute, fontSize: 13, marginTop: 4, marginBottom: 16, marginLeft: 28 },
    roomBtns: { flexDirection: 'row', gap: 12, marginBottom: 18 },
    big: { flex: 1, borderRadius: 14, paddingVertical: 16, alignItems: 'center', borderWidth: 1.5 },
    on: { borderColor: 'rgba(255,209,102,0.4)', backgroundColor: 'rgba(255,209,102,0.08)' },
    off: { borderColor: 'rgba(91,139,255,0.4)', backgroundColor: 'rgba(91,139,255,0.08)' },
    dev: { flexDirection: 'row', alignItems: 'center', marginBottom: 10 },
    devMain: { flexDirection: 'row', alignItems: 'center', gap: 12, flex: 1 },
    devIcon: { fontSize: 24 },
    devName: { color: C.txt, fontSize: 16, fontWeight: '700' },
    devType: { color: C.mute, fontSize: 12, marginTop: 2 },
    devActions: { flexDirection: 'row', alignItems: 'center', gap: 6 },
    dot: { width: 8, height: 8, borderRadius: 4 },
    star: { paddingHorizontal: 2 },
    mini: { borderRadius: 8, paddingHorizontal: 11, paddingVertical: 6, borderWidth: 1 },
    miniOn: { borderColor: 'rgba(255,209,102,0.4)', backgroundColor: 'rgba(255,209,102,0.08)' },
    miniOff: { borderColor: 'rgba(91,139,255,0.4)', backgroundColor: 'rgba(91,139,255,0.08)' },
    miniTxt: { fontSize: 12, fontWeight: '700' },
});
