/** Biometric lock gate — shown over the app when app-lock is enabled, until
 *  the user passes Face/Touch ID (or device passcode). */
import React, { useEffect } from 'react';
import { View, Text, TouchableOpacity, StyleSheet } from 'react-native';
import { C, btnPrimary, btnText } from '../theme';
import { useApp } from '../state/AppState';

export default function LockScreen() {
    const { unlock } = useApp();

    useEffect(() => {
        unlock();
    }, []); // auto-prompt on mount

    return (
        <View style={s.wrap}>
            <Text style={s.lock}>🔒</Text>
            <Text style={s.title}>Smartyy Home is locked</Text>
            <Text style={s.sub}>Authenticate to continue</Text>
            <TouchableOpacity
                style={[btnPrimary, { marginTop: 24, paddingHorizontal: 32 }]}
                onPress={unlock}
            >
                <Text style={btnText}>Unlock</Text>
            </TouchableOpacity>
        </View>
    );
}

const s = StyleSheet.create({
    wrap: {
        flex: 1,
        backgroundColor: C.bg,
        alignItems: 'center',
        justifyContent: 'center',
        padding: 24,
    },
    lock: { fontSize: 56, marginBottom: 16 },
    title: { color: C.txt, fontSize: 20, fontWeight: '800' },
    sub: { color: C.mute, fontSize: 14, marginTop: 6 },
});
