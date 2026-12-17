// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.Build;
import android.os.Looper;
import android.os.Process;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;

import java.io.Closeable;
import java.io.File;
import java.io.FileDescriptor;
import java.io.IOException;

import static android.os.MessageQueue.OnFileDescriptorEventListener.EVENT_INPUT;

/** Foreground phone only. No polling thread, subscription or retained reading while idle.
 * An authorized guest open of /dev/idroid-ps gets one record, never a subscription ID. */
final class PacketSource {
    private LocalSocket bound;
    private LocalServerSocket listener;
    private PacketQuery pending;

    // This is a lifecycle gate. The kernel still checks the executable and entitlement.
    private static boolean readerPresent(Context app) {
        try {
            File reader = new File(app.getFilesDir(), "root/usr/local/bin/psreader");
            return OsConstants.S_ISREG(Os.lstat(reader.getPath()).st_mode);
        } catch (ErrnoException | RuntimeException missing) {
            return false;
        }
    }

    void active(Context c, boolean foreground) {
        if (!foreground || Build.VERSION.SDK_INT < 34 || Device.current(c) != Device.PHONE ||
                !readerPresent(c)) {
            stop();
            return;
        }
        if (listener != null) return;
        Context app = c.getApplicationContext();
        File path = new File(app.getFilesDir(), "packet-service.sock");
        try {
            // Remove only a previous foreground session's socket, never a regular file.
            try {
                if (!OsConstants.S_ISSOCK(Os.lstat(path.getPath()).st_mode)) return;
                Os.remove(path.getPath());
            } catch (ErrnoException missing) {
                if (missing.errno != OsConstants.ENOENT) return;
            }
            bound = new LocalSocket(LocalSocket.SOCKET_SEQPACKET);
            bound.bind(new LocalSocketAddress(path.getPath(), LocalSocketAddress.Namespace.FILESYSTEM));
            FileDescriptor fd = bound.getFileDescriptor();
            listener = new LocalServerSocket(fd);
            Os.fcntlInt(fd, OsConstants.F_SETFL, OsConstants.O_NONBLOCK);
            Looper.myQueue().addOnFileDescriptorEventListener(fd, EVENT_INPUT, (ready, events) -> {
                if (listener == null || ready != bound.getFileDescriptor()) return 0;
                if ((events & EVENT_INPUT) == 0 || !readerPresent(app)) {
                    stop();
                    return 0;
                }
                accept(app);
                return listener == null ? 0 : EVENT_INPUT;
            });
        } catch (IOException | ErrnoException | RuntimeException unavailable) {
            stop();
        }
    }

    private void accept(Context app) {
        LocalSocket peer = null;
        try {
            peer = listener.accept();
            if (pending == null && peer.getPeerCredentials().getUid() == Process.myUid()) {
                Os.fcntlInt(peer.getFileDescriptor(), OsConstants.F_SETFL, OsConstants.O_NONBLOCK);
                LocalSocket target = peer;
                PacketQuery query = new PacketQuery();
                pending = query;
                query.start(app, answer -> {
                    pending = null;
                    if (!readerPresent(app)) {
                        answer = '?';
                        stop();
                    }
                    try { target.getOutputStream().write(query.validated(app, answer)); }
                    catch (IOException disconnected) { /* Do not replay to another client. */ }
                    finally { close(target); }
                });
                return;
            }
        } catch (IOException | ErrnoException unavailable) { /* No observation. */ }
        close(peer);
    }

    private void stop() {
        if (pending != null) pending.cancel();
        if (listener != null) Looper.myQueue().removeOnFileDescriptorEventListener(bound.getFileDescriptor());
        close(listener);
        close(bound);
        listener = null;
        bound = null;
    }

    private static void close(Closeable socket) {
        if (socket == null) return;
        try { socket.close(); } catch (IOException ignored) { }
    }
}
