/**
 * Push notifications — SCAFFOLD.
 *
 * ┌─────────────────────────────────────────────────────────────────────┐
 * │  STUBBED INTEGRATION POINT — needs credentials only AbedX69 can     │
 * │  create:                                                            │
 * │    • Android: a Firebase project + google-services.json, then set   │
 * │      the FCM server key in the Expo dashboard (or switch to a bare  │
 * │      workflow and wire FCM directly).                               │
 * │    • iOS: an Apple Developer account + APNs key uploaded to Expo.   │
 * │                                                                     │
 * │  Server side there is NO push endpoint yet — cloud-backend would    │
 * │  need e.g. POST /push/register {expo_token} + a sender that fires   │
 * │  on telemetry alerts. registerForPush() below already obtains the   │
 * │  Expo push token and logs it, so once credentials exist the only    │
 * │  work is storing the token server-side and posting to Expo's push   │
 * │  API (https://exp.host/--/api/v2/push/send).                        │
 * └─────────────────────────────────────────────────────────────────────┘
 *
 * Local notifications (below) work TODAY with zero credentials — the app
 * uses them to alert on device-offline / door-at-night style events it
 * observes over the websocket while foregrounded.
 */
import { Platform } from 'react-native';
import * as Notifications from 'expo-notifications';
import { getToken, registerPushToken } from '../api/client';

Notifications.setNotificationHandler({
    handleNotification: async () => ({
        shouldShowAlert: true,
        shouldPlaySound: false,
        shouldSetBadge: false,
    }),
});

/** Ask permission + fetch the Expo push token (logged, not yet sent anywhere). */
export async function registerForPush() {
    try {
        const { status } = await Notifications.requestPermissionsAsync();
        if (status !== 'granted') return null;
        // NOTE: getExpoPushTokenAsync needs an EAS projectId once FCM/APNs
        // credentials exist. Until then this may throw on some platforms —
        // that's the stub boundary.
        const token = (await Notifications.getExpoPushTokenAsync()).data;
        // Register the token server-side so the backend can push to this device.
        // Only attempt when signed in (endpoint requires auth).
        if (getToken()) {
            try {
                await registerPushToken(token, Platform.OS);
            } catch (e) {
                console.log('[push] token register failed (will retry next launch):', e.message);
            }
        }
        return token;
    } catch (e) {
        console.log('[push] unavailable (needs EAS projectId + FCM/APNs creds):', e.message);
        return null;
    }
}

/** Fire a local notification immediately (works without any credentials). */
export function localNotify(title, body) {
    return Notifications.scheduleNotificationAsync({
        content: { title, body },
        trigger: null,
    }).catch(() => {});
}
