/** Energy & telemetry — history charts per device/metric. Pulls the readings
 *  the cloud backend already stores (GET /devices/{uid}/telemetry) and renders
 *  a lightweight bar chart with min/avg/max, no native chart dependency. */
import React, { useEffect, useState, useCallback } from 'react';
import { View, Text, ScrollView, RefreshControl, TouchableOpacity, StyleSheet } from 'react-native';
import { C, card } from '../theme';
import { useApp } from '../state/AppState';

const MAX_BARS = 40; // keep bars readable at phone width

function Sparkbars({ values }) {
    if (!values.length) return null;
    const shown = values.slice(-MAX_BARS); // most recent points
    const min = Math.min(...shown),
        max = Math.max(...shown);
    const span = max - min || 1;
    return (
        <View style={s.chart}>
            {shown.map((v, i) => {
                const h = 6 + ((v - min) / span) * 54; // 6..60 px
                return <View key={i} style={[s.bar, { height: h }]} />;
            })}
        </View>
    );
}

function MetricCard({ metric, readings }) {
    const values = readings.map((r) => r.value);
    const min = Math.min(...values),
        max = Math.max(...values);
    const avg = values.reduce((a, b) => a + b, 0) / values.length;
    const latest = values[values.length - 1];
    return (
        <View style={[card, { marginBottom: 12 }]}>
            <View style={s.metricTop}>
                <Text style={s.metric}>{metric}</Text>
                <Text style={s.latest}>{latest.toFixed(1)}</Text>
            </View>
            <Sparkbars values={values} />
            <View style={s.stats}>
                <Text style={s.stat}>min {min.toFixed(1)}</Text>
                <Text style={s.stat}>avg {avg.toFixed(1)}</Text>
                <Text style={s.stat}>max {max.toFixed(1)}</Text>
                <Text style={s.stat}>{values.length} pts</Text>
            </View>
        </View>
    );
}

const POWER_KEYS = ['power', 'watts', 'wattage', 'w'];

function CostCard({ readings, rate }) {
    const values = readings.map((r) => r.value);
    const avgW = values.reduce((a, b) => a + b, 0) / values.length;
    const dailyKwh = (avgW / 1000) * 24;
    const dailyCost = dailyKwh * rate;
    return (
        <View style={[card, { marginBottom: 12, borderColor: 'rgba(255,209,102,0.3)' }]}>
            <Text style={s.costTitle}>💡 Estimated running cost</Text>
            <View style={s.costRow}>
                <View style={s.costCell}>
                    <Text style={s.costNum}>{Math.round(avgW)}</Text>
                    <Text style={s.costLbl}>avg watts</Text>
                </View>
                <View style={s.costCell}>
                    <Text style={s.costNum}>{dailyKwh.toFixed(2)}</Text>
                    <Text style={s.costLbl}>kWh/day</Text>
                </View>
                <View style={s.costCell}>
                    <Text style={[s.costNum, { color: C.gold }]}>{dailyCost.toFixed(2)}</Text>
                    <Text style={s.costLbl}>/ day</Text>
                </View>
                <View style={s.costCell}>
                    <Text style={[s.costNum, { color: C.gold }]}>
                        {(dailyCost * 30).toFixed(0)}
                    </Text>
                    <Text style={s.costLbl}>/ month</Text>
                </View>
            </View>
            <Text style={s.costHint}>At {rate.toFixed(2)}/kWh · edit the rate in Settings</Text>
        </View>
    );
}

export default function EnergyScreen() {
    const { devices, rate, api } = useApp();
    const [sel, setSel] = useState(null);
    const [byMetric, setByMetric] = useState({});
    const [loading, setLoading] = useState(false);

    // Prefer a device that actually reports telemetry.
    useEffect(() => {
        if (!sel && devices.length) {
            const sensor = devices.find((d) => d.device_type === 'sensor_node') || devices[0];
            setSel(sensor.uid);
        }
    }, [devices, sel]);

    const load = useCallback(async () => {
        if (!sel) return;
        setLoading(true);
        try {
            const rows = await api.telemetry(sel, null, 100);
            const grouped = {};
            (rows || []).forEach((r) => {
                (grouped[r.metric] = grouped[r.metric] || []).push(r);
            });
            // API returns newest-first; reverse so charts read left→right in time.
            Object.keys(grouped).forEach((k) => grouped[k].reverse());
            setByMetric(grouped);
        } catch {
            setByMetric({});
        }
        setLoading(false);
    }, [sel, api]);

    useEffect(() => {
        load();
    }, [load]);

    const metrics = Object.keys(byMetric);
    const powerKey = metrics.find((m) => POWER_KEYS.includes(m.toLowerCase()));

    return (
        <ScrollView
            style={s.wrap}
            contentContainerStyle={{ padding: 16, paddingTop: 54, paddingBottom: 40 }}
            refreshControl={
                <RefreshControl refreshing={loading} onRefresh={load} tintColor={C.dim} />
            }
        >
            <Text style={s.h1}>Energy & sensors</Text>

            <ScrollView
                horizontal
                showsHorizontalScrollIndicator={false}
                contentContainerStyle={{ gap: 8, paddingVertical: 12 }}
            >
                {devices.map((d) => (
                    <TouchableOpacity
                        key={d.uid}
                        onPress={() => setSel(d.uid)}
                        style={[s.chip, sel === d.uid && s.chipOn]}
                    >
                        <Text style={[s.chipTxt, sel === d.uid && { color: C.bg }]}>{d.name}</Text>
                    </TouchableOpacity>
                ))}
            </ScrollView>

            {metrics.length === 0 && (
                <Text style={s.empty}>
                    {loading ? 'Loading…' : 'No telemetry for this device yet.'}
                </Text>
            )}

            {powerKey ? (
                <CostCard readings={byMetric[powerKey]} rate={rate} />
            ) : (
                metrics.length > 0 && (
                    <View style={[card, { marginBottom: 12 }]}>
                        <Text style={s.costTitle}>💡 Running cost</Text>
                        <Text style={s.costHint}>
                            This device doesn't report power. Cost estimates need a metering smart
                            plug that sends a “power” reading (watts).
                        </Text>
                    </View>
                )
            )}

            {metrics.map((m) => (
                <MetricCard key={m} metric={m} readings={byMetric[m]} />
            ))}
        </ScrollView>
    );
}

const s = StyleSheet.create({
    wrap: { flex: 1, backgroundColor: C.bg },
    h1: { color: C.txt, fontSize: 26, fontWeight: '800' },
    chip: {
        borderWidth: 1,
        borderColor: C.line2,
        borderRadius: 999,
        paddingVertical: 7,
        paddingHorizontal: 14,
    },
    chipOn: { backgroundColor: C.teal, borderColor: 'transparent' },
    chipTxt: { color: C.dim, fontSize: 13, fontWeight: '600' },
    metricTop: { flexDirection: 'row', alignItems: 'baseline', justifyContent: 'space-between' },
    metric: { color: C.txt, fontSize: 16, fontWeight: '700', textTransform: 'capitalize' },
    latest: { color: C.teal, fontSize: 22, fontWeight: '800' },
    chart: { flexDirection: 'row', alignItems: 'flex-end', gap: 2, height: 64, marginVertical: 12 },
    bar: { flex: 1, backgroundColor: C.blue, borderRadius: 2, minWidth: 2 },
    stats: { flexDirection: 'row', justifyContent: 'space-between' },
    stat: { color: C.mute, fontSize: 12 },
    empty: { color: C.mute, textAlign: 'center', marginTop: 30 },
    costTitle: { color: C.txt, fontSize: 15, fontWeight: '700', marginBottom: 10 },
    costRow: { flexDirection: 'row', justifyContent: 'space-between' },
    costCell: { alignItems: 'center', flex: 1 },
    costNum: { color: C.txt, fontSize: 18, fontWeight: '800' },
    costLbl: { color: C.mute, fontSize: 10, marginTop: 2 },
    costHint: { color: C.mute, fontSize: 11, marginTop: 10, lineHeight: 15 },
});
