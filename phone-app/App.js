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
import DevicesScreen from './src/screens/DevicesScreen';
import DeviceDetailScreen from './src/screens/DeviceDetailScreen';
import ScenesScreen from './src/screens/ScenesScreen';
import SettingsScreen from './src/screens/SettingsScreen';

const Tab = createBottomTabNavigator();
const Stack = createNativeStackNavigator();

function DevicesStack() {
  return (
    <Stack.Navigator screenOptions={{ headerShown: false }}>
      <Stack.Screen name="DevicesList" component={DevicesScreen} />
      <Stack.Screen name="DeviceDetail" component={DeviceDetailScreen} />
    </Stack.Navigator>
  );
}

const theme = {
  ...DarkTheme,
  colors: { ...DarkTheme.colors, background: C.bg, card: C.surface, border: C.line },
};

function Tabs() {
  return (
    <Tab.Navigator screenOptions={({ route }) => ({
      headerShown: false,
      tabBarStyle: { backgroundColor: C.surface, borderTopColor: C.line },
      tabBarActiveTintColor: C.teal,
      tabBarInactiveTintColor: C.mute,
      tabBarIcon: ({ color }) => (
        <Text style={{ fontSize: 18, color }}>
          {{ Devices: '⌂', Scenes: '✦', Settings: '⚙' }[route.name]}
        </Text>
      ),
    })}>
      <Tab.Screen name="Devices" component={DevicesStack} />
      <Tab.Screen name="Scenes" component={ScenesScreen} />
      <Tab.Screen name="Settings" component={SettingsScreen} />
    </Tab.Navigator>
  );
}

function Root() {
  const { booted, user } = useApp();
  if (!booted) {
    return (
      <View style={{ flex: 1, backgroundColor: C.bg, alignItems: 'center', justifyContent: 'center' }}>
        <ActivityIndicator color={C.blue} />
      </View>
    );
  }
  return user ? <Tabs /> : <LoginScreen />;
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
