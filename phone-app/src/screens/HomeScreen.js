/** Home dashboard — at-a-glance status, quick actions, favorites, and room
 *  cards with whole-room control. The customizable landing screen. */
import React, { useEffect, useState, useCallback } from 'react';
import { View, Text, ScrollView, RefreshControl, TouchableOpacity, StyleSheet } from 'react-native';
import { C, card, btnText } from '../theme';
import { useApp } from '../state/AppState';
import { queuedCount } from '../api/client';
import { swallow } from '../lib/errors';

const TYPE_ICON = {
    smart_light: '💡',
    smart_socket: '🔌',
    sensor_node: '🌡️',
    garage: '🚪',
    controller: '🖥️',
    room_controller: '🎛️',
};

function greeting() {
    const h = new Date().getHours();
    if (h < 12) return 'Good morning';
    if (h < 18) return 'Good afternoon';
    return 'Good evening';
}

function ago(ts) {
    const s = Math.round((Date.now() - ts) / 1000);
    if (s < 60) return 'just now';
    if (s < 3600) return Math.floor(s / 60) + 'm ago';
    if (s < 86400) return Math.floor(s / 3600) + 'h ago';
    return Math.floor(s / 86400) + 'd ago';
}

export default function HomeScreen({ navigation }) {
    const {
        devices,
        rooms,
        favorites,
        automations,
        activity,
        wsUp,
        refreshDevices,
        controlRoom,
        controlAll,
        toggleFavorite,
    } = useApp();
    const [refreshing, setRefreshing] = useState(false);
    const [busy, setBusy] = useState(null);
    const [queued, setQueued] = useState(0);

    const refresh = useCallback(async () => {
        setRefreshing(true);
        try {
            await refreshDevices();
        } catch (e) {
            swallow(e, 'HomeScreen');
        }
        queuedCount()
            .then(setQueued)
            .catch(() => {});
        setRefreshing(false);
    }, [refreshDevices]);

    useEffect(() => {
        refresh();
    }, []);

    const onlineCount = devices.filter((d) => d.online).length;
    const offlineCount = devices.length - onlineCount;
    const activeAutos = automations.filter((a) => a.enabled).length;
    const favDevices = favorites.map((uid) => devices.find((d) => d.uid === uid)).filter(Boolean);

    const runAll = async (cmd) => {
        setBusy('all-' + cmd);
        try {
            await controlAll(cmd);
        } finally {
            setBusy(null);
        }
    };
    const runRoom = async (name, cmd) => {
        setBusy(name + '-' + cmd);
        try {
            await controlRoom(name, cmd);
        } finally {
            setBusy(null);
        }
    };

    return (
        <ScrollView
            style={s.wrap}
            contentContainerStyle={{ padding: 16, paddingTop: 54, paddingBottom: 40 }}
            refreshControl={
                <RefreshControl refreshing={refreshing} onRefresh={refresh} tintColor={C.dim} />
            }
        >
            {/* header */}
            <View style={s.header}>
                <View style={{ flex: 1 }}>
                    <Text style={s.hello}>{greeting()}</Text>
                    <Text style={s.sub}>
                        {onlineCount} of {devices.length} online · {rooms.length} room
                        {rooms.length === 1 ? '' : 's'}
                    </Text>
                </View>
                <Text style={{ color: wsUp ? C.teal : C.mute, fontSize: 12 }}>
                    {wsUp ? '● live' : '○ polling'}
                </Text>
            </View>

            {/* home health strip */}
            <View style={s.health}>
                <View style={s.stat}>
                    <Text style={[s.statNum, { color: offlineCount ? C.pink : C.teal }]}>
                        {offlineCount}
                    </Text>
                    <Text style={s.statLbl}>offline</Text>
                </View>
                <View style={s.statDiv} />
                <View style={s.stat}>
                    <Text style={[s.statNum, { color: C.txt }]}>{activeAutos}</Text>
                    <Text style={s.statLbl}>automations</Text>
                </View>
                <View style={s.statDiv} />
                <View style={s.stat}>
                    <Text style={[s.statNum, { color: queued ? C.gold : C.txt }]}>{queued}</Text>
                    <Text style={s.statLbl}>queued</Text>
                </View>
            </View>

            {/* quick actions */}
            <View style={s.quickRow}>
                <TouchableOpacity
                    style={[s.quick, { borderColor: C.gold }]}
                    disabled={Boolean(busy)}
                    onPress={() => runAll('ON')}
                >
                    <Text style={s.quickIcon}>☀️</Text>
                    <Text style={s.quickTxt}>All on</Text>
                </TouchableOpacity>
                <TouchableOpacity
                    style={[s.quick, { borderColor: C.blue }]}
                    disabled={Boolean(busy)}
                    onPress={() => runAll('OFF')}
                >
                    <Text style={s.quickIcon}>🌙</Text>
                    <Text style={s.quickTxt}>All off</Text>
                </TouchableOpacity>
            </View>

            {/* favorites */}
            {favDevices.length > 0 && (
                <>
                    <Text style={s.section}>Favorites · long-press to remove</Text>
                    <ScrollView
                        horizontal
                        showsHorizontalScrollIndicator={false}
                        contentContainerStyle={{ gap: 10, paddingBottom: 4 }}
                    >
                        {favDevices.map((d) => (
                            <TouchableOpacity
                                key={d.uid}
                                style={[card, s.favCard]}
                                onLongPress={() => toggleFavorite(d.uid)}
                                onPress={() => navigation.navigate('DeviceDetail', { uid: d.uid })}
                            >
                                <Text style={s.favIcon}>{TYPE_ICON[d.device_type] || '📦'}</Text>
                                <Text style={s.favName} numberOfLines={1}>
                                    {d.name}
                                </Text>
                                <View style={s.favStatus}>
                                    <View
                                        style={[
                                            s.dot,
                                            { backgroundColor: d.online ? C.teal : C.mute },
                                        ]}
                                    />
                                    <Text style={s.favStat}>{d.online ? 'online' : 'offline'}</Text>
                                </View>
                            </TouchableOpacity>
                        ))}
                    </ScrollView>
                </>
            )}

            {/* rooms */}
            <Text style={s.section}>Rooms</Text>
            {rooms.length === 0 && (
                <Text style={s.empty}>No devices yet — pair one from the Devices tab.</Text>
            )}
            {rooms.map((r) => (
                <TouchableOpacity
                    key={r.name}
                    style={[card, s.roomCard]}
                    activeOpacity={0.85}
                    onPress={() => navigation.navigate('RoomDetail', { room: r.name })}
                >
                    <View style={{ flex: 1 }}>
                        <Text style={s.roomName}>{r.name}</Text>
                        <Text style={s.roomMeta}>
                            {r.online}/{r.total} online
                            {r.controllable ? ` · ${r.controllable} controllable` : ''}
                        </Text>
                    </View>
                    {r.controllable > 0 && (
                        <View style={s.roomBtns}>
                            <TouchableOpacity
                                style={[s.roomBtn, s.roomBtnOn]}
                                disabled={Boolean(busy)}
                                onPress={() => runRoom(r.name, 'ON')}
                            >
                                <Text style={[btnText, { color: C.gold, fontSize: 12 }]}>On</Text>
                            </TouchableOpacity>
                            <TouchableOpacity
                                style={[s.roomBtn, s.roomBtnOff]}
                                disabled={Boolean(busy)}
                                onPress={() => runRoom(r.name, 'OFF')}
                            >
                                <Text style={[btnText, { color: C.blue, fontSize: 12 }]}>Off</Text>
                            </TouchableOpacity>
                        </View>
                    )}
                </TouchableOpacity>
            ))}

            {/* recent activity */}
            {activity.length > 0 && (
                <>
                    <Text style={s.section}>Recent</Text>
                    <View style={card}>
                        {activity.slice(0, 6).map((e, i) => (
                            <View key={i} style={[s.actRow, i > 0 && s.actDiv]}>
                                <Text style={s.actTxt} numberOfLines={1}>
                                    {e.text}
                                </Text>
                                <Text style={s.actAgo}>{ago(e.ts)}</Text>
                            </View>
                        ))}
                    </View>
                </>
            )}
        </ScrollView>
    );
}

const s = StyleSheet.create({
    wrap: { flex: 1, backgroundColor: C.bg },
    header: { flexDirection: 'row', alignItems: 'flex-start', marginBottom: 18 },
    hello: { color: C.txt, fontSize: 26, fontWeight: '800' },
    sub: { color: C.mute, fontSize: 13, marginTop: 4 },
    health: {
        flexDirection: 'row',
        alignItems: 'center',
        ...card,
        paddingVertical: 12,
        marginBottom: 14,
    },
    stat: { flex: 1, alignItems: 'center' },
    statNum: { fontSize: 20, fontWeight: '800' },
    statLbl: { color: C.mute, fontSize: 11, marginTop: 2 },
    statDiv: { width: 1, height: 28, backgroundColor: C.line },
    quickRow: { flexDirection: 'row', gap: 12, marginBottom: 8 },
    quick: {
        flex: 1,
        ...card,
        borderWidth: 1.5,
        alignItems: 'center',
        gap: 6,
        paddingVertical: 18,
    },
    quickIcon: { fontSize: 26 },
    quickTxt: { color: C.txt, fontWeight: '700', fontSize: 14 },
    section: {
        color: C.mute,
        fontSize: 12,
        letterSpacing: 1.5,
        textTransform: 'uppercase',
        marginTop: 20,
        marginBottom: 10,
    },
    favCard: { width: 110, alignItems: 'center', gap: 8, paddingVertical: 16 },
    favIcon: { fontSize: 28 },
    favName: { color: C.txt, fontSize: 13, fontWeight: '600', maxWidth: 90 },
    favStatus: { flexDirection: 'row', alignItems: 'center', gap: 5 },
    favStat: { color: C.mute, fontSize: 11 },
    dot: { width: 8, height: 8, borderRadius: 4 },
    roomCard: { flexDirection: 'row', alignItems: 'center', marginBottom: 10 },
    roomName: { color: C.txt, fontSize: 17, fontWeight: '700' },
    roomMeta: { color: C.mute, fontSize: 12, marginTop: 3 },
    roomBtns: { flexDirection: 'row', gap: 8 },
    roomBtn: { borderRadius: 10, paddingVertical: 8, paddingHorizontal: 16, borderWidth: 1 },
    roomBtnOn: { borderColor: 'rgba(255,209,102,0.4)', backgroundColor: 'rgba(255,209,102,0.08)' },
    roomBtnOff: { borderColor: 'rgba(91,139,255,0.4)', backgroundColor: 'rgba(91,139,255,0.08)' },
    empty: { color: C.mute, textAlign: 'center', marginTop: 20 },
    actRow: { flexDirection: 'row', alignItems: 'center', paddingVertical: 8 },
    actDiv: { borderTopWidth: 0.5, borderTopColor: C.line },
    actTxt: { color: C.dim, fontSize: 13, flex: 1 },
    actAgo: { color: C.mute, fontSize: 11, marginLeft: 8 },
});
