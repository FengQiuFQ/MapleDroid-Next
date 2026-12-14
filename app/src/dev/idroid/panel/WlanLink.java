// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.FileObserver;
import android.os.Handler;
import android.os.HandlerThread;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;

/** Nearby access points for wifid. WifiLink owns the current association. */
final class WlanLink {
    private static volatile WlanLink current;
    private final Context app;
    private final File state, refresh;

    private final HandlerThread worker = new HandlerThread("panel-wlan");
    private final Handler handler;
    private final FileObserver requests;
    private final Runnable update = this::publish;
    private final BroadcastReceiver scans = new BroadcastReceiver() {
        @Override public void onReceive(Context context, Intent intent) { refresh(); }
    };

    @SuppressWarnings("deprecation") // String constructor also works before Android 10.
    private WlanLink(Context app, File home) {
        this.app = app;
        state = new File(home, "wlan-scan");
        refresh = new File(home, "wlan-refresh");
        worker.start();
        handler = new Handler(worker.getLooper());
        requests = new FileObserver(home.getPath(), FileObserver.CLOSE_WRITE) {
            @Override public void onEvent(int event, String name) {
                if (refresh.getName().equals(name)) refresh();
            }
        };
    }

    // Only observe scans while the panel is visible. Avoid both a recurring
    // five-second disk write and a delayed reply when Settings opens.
    static void start(Context context) {
        stop();
        Context app = context.getApplicationContext();
        WlanLink link = new WlanLink(app, Kernel.home(app));
        current = link;
        IntentFilter filter = new IntentFilter(WifiManager.SCAN_RESULTS_AVAILABLE_ACTION);
        filter.addAction(WifiManager.WIFI_STATE_CHANGED_ACTION);
        if (Build.VERSION.SDK_INT >= 33) app.registerReceiver(link.scans, filter, Context.RECEIVER_NOT_EXPORTED);
        else app.registerReceiver(link.scans, filter);
        link.requests.startWatching();
        link.refresh();
    }

    static synchronized void stop() {
        WlanLink link = current;
        if (link == null) return;
        current = null;
        link.requests.stopWatching();
        link.app.unregisterReceiver(link.scans);
        link.worker.quit();
        link.state.delete();
        link.refresh.delete();
    }

    private void refresh() {
        handler.removeCallbacks(update);
        handler.post(update);
    }

    private void publish() {
        File tmp = null;
        try {
            WifiScanSnapshot.Snapshot scan = WifiScanSnapshot.readWithRsn(app);
            if (current != this) return;
            int n = scan.records.length;
            byte[] packet = new byte[2 * n];
            System.arraycopy(scan.records, 0, packet, 0, n);
            for (int i = 0; i < scan.rsn.length; i++) {
                byte[] ie = scan.rsn[i];
                if (ie.length <= 64) System.arraycopy(ie, 0, packet, n + i * 64, ie.length);
            }
            tmp = File.createTempFile("wlan-", ".tmp", state.getParentFile());
            try (FileOutputStream out = new FileOutputStream(tmp)) {
                Os.fchmod(out.getFD(), 0600);
                out.write(packet);
            }
            synchronized (WlanLink.class) {
                if (current != this) return;
                Os.rename(tmp.getPath(), state.getPath());
                tmp = null;
            }
            // Only an explicit scan request from wifid may start a real scan.
            long age = System.currentTimeMillis() - refresh.lastModified();
            if (age >= 0 && age <= 15000 && refresh.delete())
                WifiScanSnapshot.refreshIfStale(app, scan.records);
        } catch (IOException | ErrnoException | RuntimeException e) {
            if (current == this) state.delete();
            Log.w("iDroid", "Cannot update Wi-Fi state", e);
        } finally {
            if (tmp != null) tmp.delete();
        }
    }
}
