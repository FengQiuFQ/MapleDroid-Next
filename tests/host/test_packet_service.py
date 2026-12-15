# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real foreground listener and one-shot callback with isolated Android fixtures."""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PANEL = ROOT / "app/src/dev/idroid/panel"

# No Android runtime, telephony service or device data. Only model the API surface used.
APIS = {
    "android.content.Context": """
        public Context getApplicationContext() { return this; }
        public ContentResolver getContentResolver() { return new ContentResolver(); }
        public java.io.File getFilesDir() { return new java.io.File("."); }
        public java.util.concurrent.Executor getMainExecutor() { return Runnable::run; }
        public <T> T getSystemService(Class<T> c) { return c.cast(new android.telephony.TelephonyManager()); }
    """,
    "android.content.ContentResolver": "",
    "android.provider.Settings": """
        public static class Global {
            public static final String AIRPLANE_MODE_ON = "airplane_mode_on";
            public static boolean denied;
            public static int airplane;
            public static int getInt(android.content.ContentResolver resolver, String key, int fallback) {
                if (!AIRPLANE_MODE_ON.equals(key)) throw new AssertionError();
                if (denied) throw new SecurityException();
                return airplane;
            }
        }
    """,
    "dev.idroid.panel.Device": """
        static final Device PHONE = new Device();
        static Device active = PHONE;
        static Device current(android.content.Context c) { return active; }
    """,
    "android.os.Build": "public static class VERSION { public static int SDK_INT = 34; }",
    "android.os.Process": "public static int myUid() { return 1; }",
    "android.os.SystemClock": """
        public static long now;
        public static long elapsedRealtime() { return now; }
    """,
    "android.os.Handler": """
        public static Runnable expiry;
        public Handler(Looper looper) {}
        public boolean postDelayed(Runnable r, long ms) {
            if (ms != 1000 || expiry != null) throw new AssertionError();
            expiry = r;
            return true;
        }
        public void removeCallbacks(Runnable r) { if (expiry == r) expiry = null; }
    """,
    "android.os.Looper": """
        static final MessageQueue queue = new MessageQueue();
        public static Looper getMainLooper() { return new Looper(); }
        public static MessageQueue myQueue() { return queue; }
    """,
    "android.os.MessageQueue": """
        public interface OnFileDescriptorEventListener {
            int EVENT_INPUT = 1;
            int onFileDescriptorEvents(java.io.FileDescriptor fd, int events);
        }
        public OnFileDescriptorEventListener listener;
        public java.io.FileDescriptor fd;
        public void addOnFileDescriptorEventListener(java.io.FileDescriptor f, int mask, OnFileDescriptorEventListener l) {
            if (listener != null || mask != 1) throw new AssertionError();
            fd = f; listener = l;
        }
        public void removeOnFileDescriptorEventListener(java.io.FileDescriptor f) {
            if (fd != f) throw new AssertionError();
            listener = null;
        }
    """,
    "android.system.ErrnoException": "public int errno = 2;",
    "android.system.OsConstants": """
        public static final int F_SETFL = 4, O_NONBLOCK = 2048, ENOENT = 2;
        public static boolean S_ISSOCK(int mode) { return false; }
        public static boolean S_ISREG(int mode) { return mode == 1; }
    """,
    "android.system.Os": """
        public static boolean installed;
        public static Runnable onStat;
        public int st_mode = 1;
        public static Os lstat(String name) throws ErrnoException {
            if (onStat != null) onStat.run();
            if (installed && name.replace(java.io.File.separatorChar, '/').endsWith("/root/usr/local/bin/psreader"))
                return new Os();
            throw new ErrnoException();
        }
        public static void remove(String name) { throw new AssertionError(); }
        public static int fcntlInt(java.io.FileDescriptor f, int cmd, int value) throws ErrnoException { return 0; }
    """,
    "android.net.LocalSocketAddress": """
        public enum Namespace { FILESYSTEM }
        public LocalSocketAddress(String n, Namespace ns) {}
    """,
    "android.net.LocalSocket": """
        public static final int SOCKET_SEQPACKET = 3;
        public final java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        private final java.io.FileDescriptor fd = new java.io.FileDescriptor();
        public boolean closed;
        public int uid = 1;
        public LocalSocket(int type) { if (type != 3) throw new AssertionError(); }
        public void bind(LocalSocketAddress a) throws java.io.IOException {}
        public java.io.FileDescriptor getFileDescriptor() { return fd; }
        public LocalSocket getPeerCredentials() { return this; }
        public int getUid() { return uid; }
        public java.io.OutputStream getOutputStream() throws java.io.IOException {
            if (closed) throw new java.io.IOException();
            return out;
        }
        public void close() { closed = true; }
    """,
    "android.net.LocalServerSocket": """
        public static LocalSocket next;
        public LocalServerSocket(java.io.FileDescriptor f) {}
        public LocalSocket accept() throws java.io.IOException { return next; }
        public void close() {}
    """,
    "android.telephony.TelephonyCallback": """
        public interface ServiceStateListener { void onServiceStateChanged(ServiceState state); }
    """,
    "android.telephony.TelephonyManager": """
        public static final int INCLUDE_LOCATION_DATA_NONE = 0;
        public static boolean denied, failRemove;
        public static TelephonyCallback.ServiceStateListener listener;
        public static int binding;
        public int getSubscriptionId() { return binding; }
        public TelephonyManager createForSubscriptionId(int id) { binding = id; return this; }
        public void registerTelephonyCallback(int level, java.util.concurrent.Executor e, TelephonyCallback c) {
            if (level != 0 || listener != null) throw new AssertionError();
            if (denied) throw new SecurityException();
            listener = (TelephonyCallback.ServiceStateListener)c;
        }
        public void unregisterTelephonyCallback(TelephonyCallback c) {
            if (c == listener) listener = null;
            if (failRemove) throw new SecurityException();
        }
    """,
    "android.telephony.SubscriptionManager": """
        public static int active = -1;
        public static final int INVALID_SUBSCRIPTION_ID = -1;
        public static Integer preferred;
        public static int getDefaultDataSubscriptionId() { return preferred == null ? active : preferred; }
        public static boolean denied;
        public static int getActiveDataSubscriptionId() {
            if (denied) throw new SecurityException();
            return active;
        }
        public static boolean isUsableSubscriptionId(int id) { return id >= 0 && id != Integer.MAX_VALUE; }
    """,
    "android.telephony.AccessNetworkConstants": "public static final int TRANSPORT_TYPE_WWAN = 1;",
    "android.telephony.NetworkRegistrationInfo": """
        public static final int DOMAIN_PS = 2;
        private final int domain, transport;
        private final boolean value;
        public NetworkRegistrationInfo(int d, int t, boolean v) { domain = d; transport = t; value = v; }
        public int getTransportType() { return transport; }
        public int getDomain() { return domain; }
        public boolean isNetworkRegistered() { return value; }
    """,
    "android.telephony.ServiceState": """
        public static final int STATE_POWER_OFF = 3;
        public int state;
        public int getState() { return state; }
        private final NetworkRegistrationInfo[] list;
        public ServiceState(NetworkRegistrationInfo... entries) { list = entries; }
        public java.util.List<NetworkRegistrationInfo> getNetworkRegistrationInfoList() {
            return java.util.Arrays.asList(list);
        }
    """,
}

DRIVER = """
package dev.idroid.panel;
import android.content.Context;
import android.net.*;
import android.os.*;
import android.provider.Settings;
import android.telephony.*;
import static android.telephony.TelephonyManager.*;

public class Replay {
    static MessageQueue queue = Looper.myQueue();
    static LocalSocket open(int uid) {
        LocalSocket peer = new LocalSocket(3);
        peer.uid = uid;
        LocalServerSocket.next = peer;
        queue.listener.onFileDescriptorEvents(queue.fd, 1);
        return peer;
    }
    static void expect(LocalSocket peer, String wire) {
        assert peer.closed && peer.out.toString().equals(wire) : wire;
        if (!wire.isEmpty()) {
            assert listener == null && Handler.expiry == null;
            System.out.print(peer.out);
        }
    }
    public static void main(String[] args) {
        Context app = new Context();
        PacketSource source = new PacketSource();
        android.system.Os.installed = true;
        Build.VERSION.SDK_INT = 33;
        source.active(app, true);
        assert queue.listener == null;
        Build.VERSION.SDK_INT = 34;
        Device.active = new Device();
        source.active(app, true);
        assert queue.listener == null;
        Device.active = Device.PHONE;
        android.system.Os.installed = false;
        source.active(app, true);
        assert queue.listener == null;
        android.system.Os.installed = true;
        source.active(app, true);
        assert listener == null;
        expect(open(2), "");
        // Same app ID in another Android user is not the same peer.
        int otherUser = 100000 + android.os.Process.myUid();
        expect(open(otherUser), "");
        assert listener == null && Handler.expiry == null;
        expect(open(1), "?");
        SubscriptionManager.active = 4;
        denied = true;
        expect(open(1), "?");
        denied = false;
        NetworkRegistrationInfo yes = new NetworkRegistrationInfo(3, 1, true);
        NetworkRegistrationInfo no = new NetworkRegistrationInfo(2, 1, false);
        NetworkRegistrationInfo voice = new NetworkRegistrationInfo(1, 1, true);
        NetworkRegistrationInfo wlan = new NetworkRegistrationInfo(2, 2, true);
        LocalSocket a = open(1);
        assert binding == 4;
        expect(open(otherUser), "");
        assert !a.closed && listener != null;
        expect(open(1), "");
        TelephonyCallback.ServiceStateListener retired = listener;
        SubscriptionManager.active = 5;
        retired.onServiceStateChanged(new ServiceState(yes));
        expect(a, "?");
        LocalSocket b = open(1);
        assert binding == 5;
        listener.onServiceStateChanged(new ServiceState(voice, no, wlan));
        expect(b, "-");
        SubscriptionManager.active = 4;
        LocalSocket again = open(1);
        retired.onServiceStateChanged(new ServiceState(no));
        assert !again.closed && binding == 4;
        listener.onServiceStateChanged(new ServiceState(yes));
        expect(again, "+");
        for (ServiceState invalid : new ServiceState[]{null, new ServiceState(voice, wlan),
                new ServiceState(yes, no), new ServiceState(yes, yes)}) {
            a = open(1);
            listener.onServiceStateChanged(invalid);
            expect(a, "?");
        }
        a = open(1);
        SubscriptionManager.denied = true;
        listener.onServiceStateChanged(new ServiceState(yes));
        expect(a, "?");
        SubscriptionManager.denied = false;
        a = open(1);
        Handler.expiry.run();
        expect(a, "?");
        a = open(1);
        a.close();
        listener.onServiceStateChanged(new ServiceState(yes));
        expect(a, "");
        a = open(1);
        retired = listener;
        failRemove = true;
        source.active(app, false);
        expect(a, "?");
        assert queue.listener == null;
        failRemove = false;
        source.active(app, true);
        a = open(1);
        retired.onServiceStateChanged(new ServiceState(yes));
        listener.onServiceStateChanged(new ServiceState(no));
        expect(a, "-");
        a = open(1);
        listener.onServiceStateChanged(new ServiceState(yes));
        expect(a, "+");
        // The callback was queued before the timeout, but the looper was blocked.
        a = open(1);
        SystemClock.now += 999;
        listener.onServiceStateChanged(new ServiceState(yes));
        expect(a, "+");
        a = open(1);
        SystemClock.now += 1000;
        listener.onServiceStateChanged(new ServiceState(yes));
        expect(a, "?");
        a = open(1);
        SystemClock.now += 1100;
        listener.onServiceStateChanged(new ServiceState(no));
        expect(a, "?");
        // A subscription change during the last filesystem check must win.
        a = open(1);
        android.system.Os.onStat = () -> SubscriptionManager.active = 5;
        listener.onServiceStateChanged(new ServiceState(yes));
        android.system.Os.onStat = null;
        expect(a, "?");
        // A staged QA reader can be removed while the panel stays visible.
        a = open(1);
        assert binding == 5;
        retired = listener;
        android.system.Os.installed = false;
        retired.onServiceStateChanged(new ServiceState(yes));
        expect(a, "?");
        assert queue.listener == null;
        android.system.Os.installed = true;
        source.active(app, true);
        a = open(1);
        retired.onServiceStateChanged(new ServiceState(yes));
        assert !a.closed;
        listener.onServiceStateChanged(new ServiceState(no));
        expect(a, "-");
        // Removing the active line during an open invalidates its outstanding read.
        a = open(1);
        retired = listener;
        SubscriptionManager.active = -1;
        retired.onServiceStateChanged(new ServiceState(yes));
        expect(a, "?");
        expect(open(1), "?");
        SubscriptionManager.active = 4;
        a = open(1);
        retired.onServiceStateChanged(new ServiceState(yes));
        assert !a.closed && binding == 4;
        failRemove = true;
        listener.onServiceStateChanged(new ServiceState(yes));
        failRemove = false;
        expect(a, "?");
        // Airplane mode can precede the power-off callback, or clear before
        // the new radio has replaced the old registration list.
        a = open(1);
        Settings.Global.airplane = 1;
        listener.onServiceStateChanged(new ServiceState(yes));
        expect(a, "?");
        expect(open(1), "?");
        Settings.Global.airplane = 0;
        a = open(1);
        Settings.Global.denied = true;
        listener.onServiceStateChanged(new ServiceState(no));
        expect(a, "?");
        Settings.Global.denied = false;
        ServiceState off = new ServiceState(yes);
        off.state = ServiceState.STATE_POWER_OFF;
        a = open(1);
        listener.onServiceStateChanged(off);
        expect(a, "?");
        // The temporary active line need not be the preferred data SIM.
        SubscriptionManager.preferred = 5;
        a = open(1);
        assert binding == 4 && listener != null;
        listener.onServiceStateChanged(new ServiceState(yes));
        expect(a, "+");
        SubscriptionManager.active = -1;
        expect(open(1), "?");
        SubscriptionManager.preferred = null;
        SubscriptionManager.active = 4;
        a = open(1);
        listener.onServiceStateChanged(new ServiceState(yes));
        expect(a, "+");
        android.system.Os.installed = false;
        queue.listener.onFileDescriptorEvents(queue.fd, 1);
        assert queue.listener == null && listener == null;
        android.system.Os.installed = true;
        source.active(app, true);
        android.system.Os.installed = false;
        source.active(app, true);
        assert queue.listener == null && listener == null;
        source.active(app, false);
    }
}
"""


def replay(work):
    files = [PANEL / "PacketSource.java", PANEL / "PacketQuery.java", PANEL / "PacketLine.java"]
    for name, body in APIS.items():
        package, _, cls = name.rpartition(".")
        parent = (" extends Exception" if cls == "ErrnoException" else
                  " implements java.io.Closeable" if cls in ("LocalSocket", "LocalServerSocket") else "")
        path = work / (cls + ".java")
        path.write_text(f"package {package}; public class {cls}{parent} {{{body}}}")
        files.append(path)
    driver = work / "Replay.java"
    driver.write_text(DRIVER)
    subprocess.run(["javac", "--release", "8", "-Xlint:-options", "-d", work, driver, *files], check=True)
    return subprocess.check_output(["java", "-ea", "-cp", work, "dev.idroid.panel.Replay"])


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        records = replay(work)
        assert records == b"???-+???????-++????-???????+?+", records
        print("PASS: switch, loss, ambiguity, permission, timeout, cancellation, user isolation, airplane and recovery")
        if sys.platform.startswith("linux"):
            run = work / "packet-test"
            subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", ROOT / "tests/host/packetservicetest.c",
                            "-o", run], check=True)
            subprocess.run([run], input=records, check=True)
