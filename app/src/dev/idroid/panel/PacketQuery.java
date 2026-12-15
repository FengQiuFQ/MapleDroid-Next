// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.Settings;
import android.telephony.AccessNetworkConstants;
import android.telephony.NetworkRegistrationInfo;
import android.telephony.ServiceState;
import android.telephony.SubscriptionManager;
import android.telephony.TelephonyCallback;
import android.telephony.TelephonyManager;

import java.util.function.IntConsumer;

/** One foreground request, on the main looper. No cache across opens or data subscriptions.
 * API 34: isNetworkRegistered(), unlike isRegistered(), is independent of display overrides. */
final class PacketQuery extends TelephonyCallback implements TelephonyCallback.ServiceStateListener {
    private static final int TIMEOUT_MS = 1000;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable timeout = this::cancel;
    private IntConsumer reply;
    private TelephonyManager manager;
    private int id;
    private long deadline;

    private static boolean airplaneModeOff(Context app) {
        return Settings.Global.getInt(app.getContentResolver(), Settings.Global.AIRPLANE_MODE_ON, -1) == 0;
    }

    void start(Context app, IntConsumer result) {
        reply = result;
        deadline = SystemClock.elapsedRealtime() + TIMEOUT_MS;
        try {
            id = SubscriptionManager.getActiveDataSubscriptionId();
            TelephonyManager tm = app.getSystemService(TelephonyManager.class);
            if (!SubscriptionManager.isUsableSubscriptionId(id) || tm == null || !airplaneModeOff(app)) {
                cancel();
                return;
            }
            manager = tm.createForSubscriptionId(id);
            if (!handler.postDelayed(timeout, TIMEOUT_MS)) {
                cancel();
                return;
            }
            manager.registerTelephonyCallback(TelephonyManager.INCLUDE_LOCATION_DATA_NONE,
                    app.getMainExecutor(), this);
        } catch (RuntimeException unavailable) {
            cancel();
        }
    }

    private static int sample(ServiceState state) {
        if (state.getState() == ServiceState.STATE_POWER_OFF) return '?';
        NetworkRegistrationInfo only = null;
        for (NetworkRegistrationInfo info : state.getNetworkRegistrationInfoList()) {
            if ((info.getDomain() & NetworkRegistrationInfo.DOMAIN_PS) == 0 ||
                    info.getTransportType() != AccessNetworkConstants.TRANSPORT_TYPE_WWAN) continue;
            if (only != null) return '?';
            only = info;
        }
        return only == null ? '?' : only.isNetworkRegistered() ? '+' : '-';
    }

    @Override public void onServiceStateChanged(ServiceState state) {
        if (reply == null) return;
        int answer;
        try {
            answer = state == null ? '?' : sample(state);
        } catch (RuntimeException unavailable) { answer = '?'; }
        finish(answer);
    }

    void cancel() { finish('?'); }

    private void finish(int answer) {
        if (reply == null) return;
        IntConsumer result = reply;
        reply = null;  // Invalidate before unregistering, even if unregister throws.
        handler.removeCallbacks(timeout);
        if (manager != null) {
            try { manager.unregisterTelephonyCallback(this); }
            catch (RuntimeException unavailable) { answer = '?'; }
        }
        result.accept(answer);
    }

    // Check ownership after cleanup and the reader check, just before the socket write.
    int validated(Context app, int answer) {
        if (answer != '?') {
            try {
                // A queued registration can predate airplane mode or a data-line change.
                if (!airplaneModeOff(app) || manager.getSubscriptionId() != id ||
                        SubscriptionManager.getActiveDataSubscriptionId() != id)
                    answer = '?';
            } catch (RuntimeException unavailable) { answer = '?'; }
        }
        // A blocked looper can deliver a queued callback before its timeout runnable.
        return SystemClock.elapsedRealtime() < deadline ? answer : '?';
    }
}
