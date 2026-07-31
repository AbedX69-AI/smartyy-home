/** Scenes — tap to fan a command list out across matching devices.
 *  Scenes live on the phone (cloud-backend has no scene storage);
 *  users can add simple custom scenes. */
import React, { useState } from 'react';
import { View, Text, FlatList, TouchableOpacity, TextInput, StyleSheet } from 'react-native';
import { C, card, btn, btnPrimary, btnText, input } from '../theme';
import { useApp } from '../state/AppState';

export default function ScenesScreen() {
    const { scenes, runScene, saveScenes, devices } = useApp();
    const [result, setResult] = useState(null);
    const [busyId, setBusyId] = useState(null);
    const [adding, setAdding] = useState(false);
    const [newName, setNewName] = useState('');
    const [newCmd, setNewCmd] = useState('OFF');
    const [newMatch, setNewMatch] = useState('*');

    async function fire(scene) {
        setBusyId(scene.id);
        setResult(null);
        const r = await runScene(scene);
        setBusyId(null);
        setResult({ scene: scene.name, lines: r.length ? r : ['(no matching devices)'] });
    }

    function addScene() {
        if (!newName.trim()) return;
        const scene = {
            id: 'user-' + Date.now(),
            name: newName.trim(),
            icon: '⭐',
            cmds: [{ match: newMatch.trim() || '*', cmd: newCmd.trim().toUpperCase() || 'OFF' }],
        };
        saveScenes([...scenes, scene]);
        setAdding(false);
        setNewName('');
    }

    function removeScene(id) {
        saveScenes(scenes.filter((sc) => sc.id !== id));
    }

    return (
        <View style={s.wrap}>
            <View style={s.topRow}>
                <Text style={s.h1}>Scenes</Text>
                <TouchableOpacity
                    style={[btn, { paddingVertical: 6 }]}
                    onPress={() => setAdding((v) => !v)}
                >
                    <Text style={btnText}>{adding ? '✕' : '+ New'}</Text>
                </TouchableOpacity>
            </View>

            {adding && (
                <View style={[card, { gap: 8, marginBottom: 12 }]}>
                    <TextInput
                        style={input}
                        placeholder="scene name"
                        placeholderTextColor={C.mute}
                        value={newName}
                        onChangeText={setNewName}
                    />
                    <TextInput
                        style={input}
                        placeholder="command (ON / OFF / TOGGLE / SET_BRIGHTNESS…)"
                        placeholderTextColor={C.mute}
                        value={newCmd}
                        onChangeText={setNewCmd}
                        autoCapitalize="characters"
                    />
                    <TextInput
                        style={input}
                        placeholder="target device_type or * (e.g. smart_light)"
                        placeholderTextColor={C.mute}
                        value={newMatch}
                        onChangeText={setNewMatch}
                        autoCapitalize="none"
                    />
                    <TouchableOpacity style={btnPrimary} onPress={addScene}>
                        <Text style={btnText}>Save scene</Text>
                    </TouchableOpacity>
                </View>
            )}

            <FlatList
                data={scenes}
                keyExtractor={(sc) => sc.id}
                numColumns={2}
                columnWrapperStyle={{ gap: 10 }}
                contentContainerStyle={{ gap: 10, paddingBottom: 20 }}
                renderItem={({ item }) => (
                    <TouchableOpacity
                        style={[card, s.scene]}
                        onPress={() => fire(item)}
                        onLongPress={() => item.id.startsWith('user-') && removeScene(item.id)}
                    >
                        <Text style={s.icon}>{item.icon}</Text>
                        <Text style={s.name}>{busyId === item.id ? 'Running…' : item.name}</Text>
                        <Text style={s.detail}>
                            {item.cmds.map((c) => `${c.cmd}→${c.match}`).join(', ')}
                        </Text>
                    </TouchableOpacity>
                )}
            />

            {result && (
                <View style={[card, { marginTop: 4 }]}>
                    <Text style={s.resTitle}>“{result.scene}” fired:</Text>
                    {result.lines.map((l, i) => (
                        <Text key={i} style={s.resLine}>
                            {l}
                        </Text>
                    ))}
                </View>
            )}
            <Text style={s.hint}>
                {devices.length === 0
                    ? 'Pair devices first — scenes fan commands out to them.'
                    : 'Long-press a custom scene to delete it.'}
            </Text>
        </View>
    );
}

const s = StyleSheet.create({
    wrap: { flex: 1, backgroundColor: C.bg, padding: 16, paddingTop: 54 },
    topRow: { flexDirection: 'row', alignItems: 'center', marginBottom: 12 },
    h1: { color: C.txt, fontSize: 26, fontWeight: '800', flex: 1 },
    scene: { flex: 1, alignItems: 'center', paddingVertical: 22 },
    icon: { fontSize: 30, marginBottom: 8 },
    name: { color: C.txt, fontWeight: '700', fontSize: 15 },
    detail: { color: C.mute, fontSize: 10, marginTop: 4, textAlign: 'center' },
    resTitle: { color: C.dim, fontWeight: '700', marginBottom: 6 },
    resLine: { color: C.teal, fontSize: 12, marginBottom: 2 },
    hint: { color: C.mute, fontSize: 11, textAlign: 'center', marginTop: 10 },
});
