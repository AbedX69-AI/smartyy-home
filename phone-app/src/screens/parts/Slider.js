/** Dependency-free slider (avoids pulling @react-native-community/slider
 *  into the POC). Pan anywhere on the track to set the value. */
import React, { useRef, useState } from 'react';
import { View, PanResponder, StyleSheet } from 'react-native';
import { C } from '../../theme';

export default function Slider({ value, min = 0, max = 100, onChange }) {
    const [width, setWidth] = useState(1);
    const widthRef = useRef(1);

    const set = (x) => {
        const clamped = Math.max(0, Math.min(1, x / widthRef.current));
        onChange(min + clamped * (max - min));
    };

    const pan = useRef(
        PanResponder.create({
            onStartShouldSetPanResponder: () => true,
            onMoveShouldSetPanResponder: () => true,
            onPanResponderGrant: (e) => set(e.nativeEvent.locationX),
            onPanResponderMove: (e) => set(e.nativeEvent.locationX),
        }),
    ).current;

    const frac = (value - min) / (max - min);

    return (
        <View
            style={s.track}
            {...pan.panHandlers}
            onLayout={(e) => {
                setWidth(e.nativeEvent.layout.width);
                widthRef.current = e.nativeEvent.layout.width;
            }}
        >
            <View style={[s.fill, { width: `${frac * 100}%` }]} />
            <View style={[s.thumb, { left: Math.max(0, frac * width - 10) }]} />
        </View>
    );
}

const s = StyleSheet.create({
    track: { height: 30, justifyContent: 'center' },
    fill: { position: 'absolute', left: 0, height: 6, borderRadius: 3, backgroundColor: C.blue },
    thumb: {
        position: 'absolute',
        width: 20,
        height: 20,
        borderRadius: 10,
        backgroundColor: C.txt,
    },
});
