/** Account, backend URL, push-notification status, sign out. */
import React, { useState, useEffect } from 'react';
import {
    View,
    Text,
    TouchableOpacity,
    TextInput,
    Switch,
    StyleSheet,
    ScrollView,
} from 'react-native';
import { C, card, btn, btnPrimary, btnText, input } from '../theme';
import { useApp } from '../state/AppState';
import { getBaseUrl, setBaseUrl, healthCheck, queuedCount } from '../api/client';
import { registerForPush } from '../push/notifications';

export default function SettingsScreen({ navigation }) {
    const { user, signOut, wsUp, biometricEnabled, enableBiometric, rate, saveRate } = useApp();
    const [apiUrl, setApiUrl] = useState('');
    const [apiState, setApiState] = useState('…');
    const [pushState, setPushState] = useState('not registered');
    const [queued, setQueued] = useState(0);
    const [rateInput, setRateInput] = useState(String(rate));

    useEffect(() => {
        queuedCount().then(setQueued);
    }, []);
    useEffect(() => {
        setRateInput(String(rate));
    }, [rate]);

    useEffect(() => {
        setApiUrl(getBaseUrl());
        check();
    }, []);

    async function check() {
        try {
            await healthCheck();
            setApiState('online');
        } catch {
            setApiState('unreachable');
        }
    }

    async function saveApi() {
        await setBaseUrl(apiUrl);
        check();
    }

    async function tryPush() {
        const token = await registerForPush();
        setPushState(
            token
                ? 'token acquired: ' + token.slice(0, 24) + '…'
                : 'stubbed — needs FCM/APNs credentials (see src/push/notifications.js)',
        );
    }

    return (
        <ScrollView style={s.wrap} contentContainerStyle={{ paddingBottom: 40 }}>
            <Text style={s.h1}>Settings</Text>

            <View style={[card, { gap: 6 }]}>
                <Text style={s.label}>Account</Text>
                <Text style={{ color: C.txt, fontSize: 15 }}>{user?.email}</Text>
                <Text style={{ color: C.mute, fontSize: 12 }}>
                    member since {user?.created_at?.slice(0, 10)}
                </Text>
                <TouchableOpacity style={[btn, { marginTop: 8 }]} onPress={signOut}>
                    <Text style={btnText}>Sign out</Text>
                </TouchableOpacity>
            </View>

            <View style={[card, { gap: 8, marginTop: 14 }]}>
                <Text style={s.label}>
                    Backend ({apiState} · ws {wsUp ? 'live' : 'down'})
                </Text>
                <TextInput
                    style={input}
                    value={apiUrl}
                    onChangeText={setApiUrl}
                    autoCapitalize="none"
                    placeholderTextColor={C.mute}
                />
                <TouchableOpacity style={btnPrimary} onPress={saveApi}>
                    <Text style={btnText}>Save</Text>
                </TouchableOpacity>
            </View>

            <View style={[card, { gap: 8, marginTop: 14 }]}>
                <View style={{ flexDirection: 'row', alignItems: 'center' }}>
                    <View style={{ flex: 1 }}>
                        <Text style={s.label}>Biometric app-lock</Text>
                        <Text style={{ color: C.mute, fontSize: 12, marginTop: 4 }}>
                            Require Face/Touch ID to open the app.
                        </Text>
                    </View>
                    <Switch
                        value={biometricEnabled}
                        onValueChange={enableBiometric}
                        trackColor={{ true: C.teal, false: C.line2 }}
                        thumbColor="#fff"
                    />
                </View>
            </View>

            <TouchableOpacity
                style={[card, { marginTop: 14, flexDirection: 'row', alignItems: 'center' }]}
                onPress={() => navigation.navigate('Sharing')}
            >
                <View style={{ flex: 1 }}>
                    <Text style={s.label}>Guest access</Text>
                    <Text style={{ color: C.mute, fontSize: 12, marginTop: 4 }}>
                        Share time-limited control of specific devices.
                    </Text>
                </View>
                <Text style={{ color: C.dim, fontSize: 22 }}>›</Text>
            </TouchableOpacity>

            <View style={[card, { gap: 8, marginTop: 14 }]}>
                <Text style={s.label}>Electricity rate (per kWh)</Text>
                <View style={{ flexDirection: 'row', gap: 8 }}>
                    <TextInput
                        style={[input, { flex: 1 }]}
                        value={rateInput}
                        onChangeText={setRateInput}
                        keyboardType="numeric"
                        placeholder="0.30"
                        placeholderTextColor={C.mute}
                    />
                    <TouchableOpacity style={btnPrimary} onPress={() => saveRate(rateInput)}>
                        <Text style={btnText}>Save</Text>
                    </TouchableOpacity>
                </View>
                <Text style={{ color: C.mute, fontSize: 11 }}>
                    Used for cost estimates on the Energy tab (needs a metering plug).
                </Text>
            </View>

            <View style={[card, { gap: 8, marginTop: 14 }]}>
                <Text style={s.label}>Offline queue</Text>
                <Text style={{ color: C.dim, fontSize: 13 }}>
                    {queued > 0
                        ? `${queued} command${queued === 1 ? '' : 's'} waiting — will send when back online.`
                        : 'No pending commands. Commands sent while offline queue here and replay on reconnect.'}
                </Text>
            </View>

            <View style={[card, { gap: 8, marginTop: 14 }]}>
                <Text style={s.label}>Push notifications</Text>
                <Text style={{ color: C.dim, fontSize: 13 }}>{pushState}</Text>
                <TouchableOpacity style={btn} onPress={tryPush}>
                    <Text style={btnText}>Register for push</Text>
                </TouchableOpacity>
                <Text style={{ color: C.mute, fontSize: 11, lineHeight: 15 }}>
                    Remote push needs Firebase (Android) / APNs (iOS) credentials — stubbed for now.
                    Local notifications (device offline alerts while the app is open) already work.
                </Text>
            </View>
        </ScrollView>
    );
}

const s = StyleSheet.create({
    wrap: { flex: 1, backgroundColor: C.bg, padding: 16, paddingTop: 54 },
    h1: { color: C.txt, fontSize: 26, fontWeight: '800', marginBottom: 12 },
    label: { color: C.mute, fontSize: 12, letterSpacing: 1.5, textTransform: 'uppercase' },
});
