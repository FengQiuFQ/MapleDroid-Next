// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.os.Build;
import android.os.SystemClock;
import android.telephony.AccessNetworkConstants;
import android.telephony.NetworkRegistrationInfo;
import android.telephony.ServiceState;
import android.telephony.SubscriptionManager;
import android.telephony.TelephonyCallback;
import android.telephony.TelephonyManager;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.concurrent.Executor;

/** Android 13+ phone. Only Android 14+ reports raw registration apart from the route.
 * The active data subscription is a local binding only, never part of the route record. */
final class PacketRegistration {
    private final Context app;
    private final Runnable changed;
    private Watch watch;
    // One lease per uninterrupted observation, not an Android subscription ID.
    // Only the foreground watcher writes, under NetworkLink.class.
    static final int MAGIC = 0x53504449;  // IDPS
    private static final int UNKNOWN = 0, UNREGISTERED = 1, REGISTERED = 2;
    private static final int LTE = 1, NR = 2; // kernel/cellular.h
    private static final long LEASE_MS = 5000;
    private static int nextLease;
    private long checkedAt;
    private int lease, packet, radio;

    PacketRegistration(Context app, Runnable changed) {
        this.app = app;
        this.changed = changed;
    }

    boolean confirmed() { return packet == REGISTERED; }

    // Renew ownership, not the age of a radio measurement. A new listener
    // must have its own callback. Never copy a subscription or SIM identifier.
    void publish() {
        if (Build.VERSION.SDK_INT < 34) return;
        if (packet == UNKNOWN && lease == 0) return;
        long now = SystemClock.elapsedRealtime();
        // A failed route retry can consume the old lease after refresh().
        // Recheck at publication, so its new timestamp cannot revive it.
        if (packet != UNKNOWN && lease != 0 && now - checkedAt >= LEASE_MS) {
            close();
            return;
        }
        if (packet == UNKNOWN) lease = 0;
        else if (lease == 0) {
            if (++nextLease == 0) ++nextLease;
            lease = nextLease;
        }
        checkedAt = now;
        BatteryLink.post(app, ByteBuffer.allocate(20).order(ByteOrder.LITTLE_ENDIAN)
                .putInt(MAGIC).putLong(checkedAt).putInt(lease)
                .putShort((short)packet).putShort((short)radio).array());
    }

    void refresh() {
        try {
            int id = PacketLine.current(app);
            if (watch != null && watch.id == id) {
                // The pinned manager can still report the old ID during a switch.
                // IDPS has no route rename to recheck ownership under Wi-Fi.
                if (watch.manager.getSubscriptionId() != id ||
                        (Build.VERSION.SDK_INT >= 34 && PacketLine.current(app) != id)) {
                    close();
                    return;
                }
                // Check expiry after the ownership reads: a stall during either
                // must not let a pre-suspend observation renew an expired lease.
                if (lease == 0 || SystemClock.elapsedRealtime() - checkedAt < LEASE_MS) return;
            }
            close();
            if (!SubscriptionManager.isUsableSubscriptionId(id)) return;
            TelephonyManager tm = app.getSystemService(TelephonyManager.class);
            if (tm == null) return;
            TelephonyManager bound = tm.createForSubscriptionId(id);
            if (bound == null || bound.getSubscriptionId() != id) return;
            watch = new Watch(id, bound);
            watch.manager.registerTelephonyCallback(TelephonyManager.INCLUDE_LOCATION_DATA_NONE,
                    Runnable::run, watch);
        } catch (RuntimeException unavailable) {
            close();
        }
    }

    void close() {
        Watch old = watch;
        watch = null;
        packet = radio = 0;
        publish();
        if (old == null) return;
        try { old.manager.unregisterTelephonyCallback(old); }
        catch (RuntimeException unavailable) { /* Retired callbacks are ignored. */ }
    }

    private static NetworkRegistrationInfo uniquePacket(ServiceState state) {
        if (state == null || state.getState() == ServiceState.STATE_POWER_OFF) return null;
        NetworkRegistrationInfo ps = null;
        for (NetworkRegistrationInfo info : state.getNetworkRegistrationInfoList()) {
            if ((info.getDomain() & NetworkRegistrationInfo.DOMAIN_PS) == 0 ||
                    info.getTransportType() != AccessNetworkConstants.TRANSPORT_TYPE_WWAN) continue;
            if (ps != null) return null;  // ambiguous, even if the entries agree
            ps = info;
        }
        return ps;
    }

    private final class Watch extends TelephonyCallback implements TelephonyCallback.ServiceStateListener {
        final int id;
        final TelephonyManager manager;
        final Executor main = app.getMainExecutor();

        Watch(int id, TelephonyManager manager) {
            this.id = id;
            this.manager = manager;
        }

        @Override public void onServiceStateChanged(ServiceState state) {
            // Timestamp before the main queue. Keep state reads and binding
            // checks on the main thread, with a timestamp per callback.
            long receivedAt = SystemClock.elapsedRealtime();
            main.execute(() -> handleServiceState(state, receivedAt));
        }

        @SuppressWarnings("deprecation")  // API 33: route hint only.
        private void handleServiceState(ServiceState state, long receivedAt) {
            synchronized (NetworkLink.class) {
                if (watch != this) return;
                int sample = 0, rat = 0;
                try {
                    NetworkRegistrationInfo ps = uniquePacket(state);
                    if (ps != null) {
                        if (Build.VERSION.SDK_INT < 34) sample = ps.isRegistered() ? REGISTERED : UNREGISTERED;
                        else if (!ps.isNetworkRegistered()) sample = UNREGISTERED;
                        else {
                            // Same WWAN record, never a display override or another SIM.
                            int tech = ps.getAccessNetworkTechnology();
                            if (tech == TelephonyManager.NETWORK_TYPE_LTE) rat = LTE;
                            if (tech == TelephonyManager.NETWORK_TYPE_NR) rat = NR;
                            sample = REGISTERED;
                        }
                    }
                } catch (SecurityException revoked) {
                    close();
                    changed.run();
                    return;
                } catch (RuntimeException unavailable) { sample = rat = 0; }
                // The active subscription may change during the read, before a
                // route callback. Only the still-bound watch may publish the result.
                refresh();
                // The first callback after a withdrawal has no lease to expire in
                // refresh(). Count lock contention and both reads before issuing one.
                if (watch == this && Build.VERSION.SDK_INT >= 34 &&
                        SystemClock.elapsedRealtime() - receivedAt >= LEASE_MS) close();
                if (watch == this) {
                    // A rapid loss/recovery can be coalesced by the transport.
                    // Even then the consumer must retire the old registration.
                    if (confirmed() && sample == UNREGISTERED) lease = 0;
                    packet = sample;
                    radio = rat;
                    publish();
                }
                // Deduplicate against the last successful publication, not the
                // last callback: an interrupted atomic rename can be retried.
                changed.run();
            }
        }
    }
}
