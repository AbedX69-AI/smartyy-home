/** Login / register + backend URL config (first screen of onboarding). */
import React, { useState, useEffect } from 'react';
import {
    View,
    Text,
    TextInput,
    TouchableOpacity,
    StyleSheet,
    KeyboardAvoidingView,
    Platform,
} from 'react-native';
import { C, card, btn, btnPrimary, btnText, input } from '../theme';
import { useApp } from '../state/AppState';
import { getBaseUrl, setBaseUrl, healthCheck } from '../api/client';

export default function LoginScreen() {
    const { signIn } = useApp();
    const [email, setEmail] = useState('');
    const [password, setPassword] = useState('');
    const [apiUrl, setApiUrl] = useState('');
    const [apiState, setApiState] = useState('…');
    const [err, setErr] = useState('');
    const [busy, setBusy] = useState(false);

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

    async function go(isRegister) {
        setErr('');
        if (!email || !password) {
            setErr('Email and password required');
            return;
        }
        setBusy(true);
        try {
            await signIn(email.trim(), password, isRegister);
        } catch (e) {
            setErr(e.message);
        } finally {
            setBusy(false);
        }
    }

    return (
        <KeyboardAvoidingView
            style={s.wrap}
            behavior={Platform.OS === 'ios' ? 'padding' : undefined}
        >
            <View style={s.logoRow}>
                <View style={s.mark}>
                    <Text style={{ fontSize: 20 }}>🏠</Text>
                </View>
                <Text style={s.title}>
                    Smartyy<Text style={{ color: C.teal }}>Home</Text>
                </Text>
            </View>
            <Text style={s.sub}>Your home, in your pocket.</Text>

            <View style={[card, { gap: 10 }]}>
                <TextInput
                    style={input}
                    placeholder="email"
                    placeholderTextColor={C.mute}
                    autoCapitalize="none"
                    keyboardType="email-address"
                    value={email}
                    onChangeText={setEmail}
                />
                <TextInput
                    style={input}
                    placeholder="password"
                    placeholderTextColor={C.mute}
                    secureTextEntry
                    value={password}
                    onChangeText={setPassword}
                />
                {err ? <Text style={s.err}>{err}</Text> : null}
                <TouchableOpacity style={btnPrimary} disabled={busy} onPress={() => go(false)}>
                    <Text style={btnText}>{busy ? '…' : 'Log in'}</Text>
                </TouchableOpacity>
                <TouchableOpacity style={btn} disabled={busy} onPress={() => go(true)}>
                    <Text style={btnText}>Create account</Text>
                </TouchableOpacity>
            </View>

            <View style={[card, { marginTop: 14, gap: 8 }]}>
                <Text style={s.hint}>Backend ({apiState})</Text>
                <TextInput
                    style={input}
                    value={apiUrl}
                    onChangeText={setApiUrl}
                    autoCapitalize="none"
                    placeholder="http://192.168.1.10:8000"
                    placeholderTextColor={C.mute}
                />
                <TouchableOpacity style={btn} onPress={saveApi}>
                    <Text style={btnText}>Set backend URL</Text>
                </TouchableOpacity>
                <Text style={s.hintSmall}>
                    Phone and backend must share a network — use your computer's LAN IP, not
                    localhost, when running on a real device.
                </Text>
            </View>
        </KeyboardAvoidingView>
    );
}

const s = StyleSheet.create({
    wrap: { flex: 1, backgroundColor: C.bg, padding: 22, justifyContent: 'center' },
    logoRow: { flexDirection: 'row', alignItems: 'center', gap: 10, justifyContent: 'center' },
    mark: {
        width: 40,
        height: 40,
        borderRadius: 12,
        backgroundColor: C.blue,
        alignItems: 'center',
        justifyContent: 'center',
    },
    title: { color: C.txt, fontSize: 24, fontWeight: '800' },
    sub: { color: C.mute, textAlign: 'center', marginVertical: 14 },
    err: { color: C.pink, fontSize: 13 },
    hint: { color: C.mute, fontSize: 12, textTransform: 'uppercase', letterSpacing: 1 },
    hintSmall: { color: C.mute, fontSize: 11, lineHeight: 15 },
});
