// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.os.Build;
import android.provider.Settings;
import android.telephony.AccessNetworkConstants;
import android.telephony.NetworkRegistrationInfo;
import android.telephony.ServiceState;
import android.telephony.SubscriptionManager;
import android.telephony.TelephonyCallback;
import android.telephony.TelephonyManager;

/** Android 13+, foreground phone on a cellular default. Serialized with NetworkLink callbacks.
 * The active data subscription is a local binding only, never part of the route record. */
final class PacketRegistration {
    private final Context app;
    private final Runnable changed;
    private Watch watch;
    private boolean confirmed;

    PacketRegistration(Context app, Runnable changed) {
        this.app = app;
        this.changed = changed;
    }

    boolean confirmed() { return confirmed; }

    void refresh() {
        try {
            // Match PacketQuery's final checks. A queued WWAN report and
            // the same active ID may outlive the radio or its binding.
            if (Settings.Global.getInt(app.getContentResolver(), Settings.Global.AIRPLANE_MODE_ON, -1) != 0) {
                close();
                return;
            }
            int id = SubscriptionManager.getActiveDataSubscriptionId();
            if (watch != null && watch.id == id) {
                if (watch.manager.getSubscriptionId() != id) close();
                return;
            }
            close();
            if (!SubscriptionManager.isUsableSubscriptionId(id)) return;
            TelephonyManager tm = app.getSystemService(TelephonyManager.class);
            if (tm == null) return;
            TelephonyManager bound = tm.createForSubscriptionId(id);
            if (bound == null || bound.getSubscriptionId() != id) return;
            watch = new Watch(id, bound);
            watch.manager.registerTelephonyCallback(TelephonyManager.INCLUDE_LOCATION_DATA_NONE,
                    app.getMainExecutor(), watch);
        } catch (RuntimeException unavailable) {
            close();
        }
    }

    void close() {
        Watch old = watch;
        watch = null;
        confirmed = false;
        if (old == null) return;
        try { old.manager.unregisterTelephonyCallback(old); }
        catch (RuntimeException unavailable) { /* Retired callbacks are ignored. */ }
    }

    @SuppressWarnings("deprecation")  // Android 13 only has isRegistered().
    private static boolean registered(ServiceState state) {
        if (state == null || state.getState() == ServiceState.STATE_POWER_OFF) return false;
        NetworkRegistrationInfo ps = null;
        for (NetworkRegistrationInfo info : state.getNetworkRegistrationInfoList()) {
            if ((info.getDomain() & NetworkRegistrationInfo.DOMAIN_PS) == 0 ||
                    info.getTransportType() != AccessNetworkConstants.TRANSPORT_TYPE_WWAN) continue;
            if (ps != null) return false;  // ambiguous, even if the entries agree
            ps = info;
        }
        return ps != null && (Build.VERSION.SDK_INT >= 34 ? ps.isNetworkRegistered() : ps.isRegistered());
    }

    private final class Watch extends TelephonyCallback implements TelephonyCallback.ServiceStateListener {
        final int id;
        final TelephonyManager manager;

        Watch(int id, TelephonyManager manager) {
            this.id = id;
            this.manager = manager;
        }

        @Override public void onServiceStateChanged(ServiceState state) {
            synchronized (NetworkLink.class) {
                if (watch != this) return;
                boolean sample;
                try { sample = registered(state); }
                catch (RuntimeException unavailable) { sample = false; }
                // The active subscription may change during the read, before a
                // route callback. Only the still-bound watch may publish the result.
                refresh();
                if (watch == this) confirmed = sample;
                // Deduplicate against the last successful publication, not the
                // last callback: an interrupted atomic rename can be retried.
                changed.run();
            }
        }
    }
}
