// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.Context;
import android.net.wifi.WifiManager;
import android.os.FileObserver;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import java.io.File;
import java.io.IOException;

/** A guest mDNS join or multicast datagram opens a short Wi-Fi receive window.
 * The guest owns the socket. No Android browse, packets or cached results. */
final class MdnsWindow extends FileObserver {
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final WifiManager.MulticastLock lock;
    private final Runnable expire = this::release;
    private boolean closed;

    @SuppressWarnings("deprecation") // String constructor for API 26-28.
    private MdnsWindow(File signal, WifiManager wifi) {
        super(signal.getPath(), CLOSE_WRITE);
        lock = wifi.createMulticastLock("iDroid:guest-mdns");
        lock.setReferenceCounted(false);
    }

    static MdnsWindow watch(Context app, File home) {
        try {
            WifiManager wifi = app.getSystemService(WifiManager.class);
            if (wifi == null) return null;
            File signal = new File(home, "mdns-receive");
            // A writer opened before pause or handover may close after we resume.
            // Watch a fresh inode, so that close belongs to the old window only.
            if (signal.isFile() && !signal.delete()) return null;
            if (!signal.createNewFile()) return null;
            MdnsWindow window = new MdnsWindow(signal, wifi);
            window.startWatching();
            return window;
        } catch (IOException | RuntimeException e) {
            Log.w("iDroid", "Guest mDNS receive unavailable", e);
            return null;
        }
    }

    @Override public void onEvent(int event, String path) {
        if ((event & CLOSE_WRITE) != 0) handler.post(this::request);
    }

    private synchronized void request() {
        if (closed) return;
        try {
            if (!lock.isHeld()) lock.acquire();
            handler.removeCallbacks(expire);
            if (!handler.postDelayed(expire, 10000)) release();
        } catch (RuntimeException e) {
            Log.w("iDroid", "Guest mDNS receive denied", e);
            close();
        }
    }

    private synchronized void release() {
        try {
            if (lock.isHeld()) lock.release();
        } catch (RuntimeException e) {
            Log.w("iDroid", "Guest mDNS release failed", e);
        }
    }

    synchronized boolean isClosed() { return closed; }

    synchronized void close() {
        closed = true;
        stopWatching();
        handler.removeCallbacks(expire);
        release();
    }
}
