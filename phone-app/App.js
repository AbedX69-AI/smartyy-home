/** Smartyy Home — mobile app entry (Expo / React Native). */
import React from 'react';
import { Text, View, ActivityIndicator } from 'react-native';
import { NavigationContainer, DarkTheme } from '@react-navigation/native';
import { createBottomTabNavigator } from '@react-navigation/bottom-tabs';
import { createNativeStackNavigator } from '@react-navigation/native-stack';
import { StatusBar } from 'expo-status-bar';

import { AppProvider, useApp } from './src/state/AppState';
import { C } from './src/theme';
import LoginScreen from './src/screens/LoginScreen';
import LockScreen from './src/screens/LockScreen';
import HomeScreen from './src/screens/HomeScreen';
import RoomDetailScreen from './src/screens/RoomDetailScreen';
import DevicesScreen from './src/screens/DevicesScreen';
import DeviceDetailScreen from './src/screens/DeviceDetailScreen';
import ScenesScreen from './src/screens/ScenesScreen';
import AutomationsScreen from './src/screens/AutomationsScreen';
import EnergyScreen from './src/screens/EnergyScreen';
import SettingsScreen from './src/screens/SettingsScreen';
import SharingScreen from './src/screens/SharingScreen';

const Tab = createBottomTabNavigator();
const Stack = createNativeStackNavigator();

function HomeStack() {
    return (
        <Stack.Navigator screenOptions={{ headerShown: false }}>
            <Stack.Screen name="HomeDash" component={HomeScreen} />
            <Stack.Screen name="RoomDetail" component={RoomDetailScreen} />
            <Stack.Screen name="DeviceDetail" component={DeviceDetailScreen} />
        </Stack.Navigator>
    );
}

function DevicesStack() {
    return (
        <Stack.Navigator screenOptions={{ headerShown: false }}>
            <Stack.Screen name="DevicesList" component={DevicesScreen} />
            <Stack.Screen name="DeviceDetail" component={DeviceDetailScreen} />
        </Stack.Navigator>
    );
}

function SettingsStack() {
    return (
        <Stack.Navigator screenOptions={{ headerShown: false }}>
            <Stack.Screen name="SettingsMain" component={SettingsScreen} />
            <Stack.Screen name="Sharing" component={SharingScreen} />
        </Stack.Navigator>
    );
}

const theme = {
    ...DarkTheme,
    colors: { ...DarkTheme.colors, background: C.bg, card: C.surface, border: C.line },
};

function Tabs() {
    return (
        <Tab.Navigator
            screenOptions={({ route }) => ({
                headerShown: false,
                tabBarStyle: { backgroundColor: C.surface, borderTopColor: C.line },
                tabBarActiveTintColor: C.teal,
                tabBarInactiveTintColor: C.mute,
                tabBarIcon: ({ color }) => (
                    <Text style={{ fontSize: 18, color }}>
                        {
                            {
                                Home: '⌂',
                                Devices: '▦',
                                Energy: '📈',
                                Auto: '⚡',
                                Scenes: '✦',
                                Settings: '⚙',
                            }[route.name]
                        }
                    </Text>
                ),
            })}
        >
            <Tab.Screen name="Home" component={HomeStack} />
            <Tab.Screen name="Devices" component={DevicesStack} />
            <Tab.Screen name="Energy" component={EnergyScreen} />
            <Tab.Screen name="Auto" component={AutomationsScreen} />
            <Tab.Screen name="Scenes" component={ScenesScreen} />
            <Tab.Screen name="Settings" component={SettingsStack} />
        </Tab.Navigator>
    );
}

function Root() {
    const { booted, user, locked } = useApp();
    if (!booted) {
        return (
            <View
                style={{
                    flex: 1,
                    backgroundColor: C.bg,
                    alignItems: 'center',
                    justifyContent: 'center',
                }}
            >
                <ActivityIndicator color={C.blue} />
            </View>
        );
    }
    if (!user) return <LoginScreen />;
    if (locked) return <LockScreen />;
    return <Tabs />;
}

export default function App() {
    return (
        <AppProvider>
            <NavigationContainer theme={theme}>
                <StatusBar style="light" />
                <Root />
            </NavigationContainer>
        </AppProvider>
    );
}
