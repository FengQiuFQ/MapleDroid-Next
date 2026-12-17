# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the real NetworkLink with a host fixture for Android callback order."""
from pathlib import Path
import subprocess
import tempfile
import unittest

PANEL = Path(__file__).resolve().parents[2] / "app/src/dev/idroid/panel"

# Keep platform and transport fixtures outside the app. The route files and
# their renames are real; capture the encoded phone records before socket I/O.
STUBS = {
    "android.content.Context": """
        public final android.net.ConnectivityManager cm = new android.net.ConnectivityManager();
        public Context getApplicationContext() { return this; }
        public ContentResolver getContentResolver() { return new ContentResolver(); }
        public java.io.File files;
        public java.io.File getFilesDir() { return files; }
        public java.util.ArrayDeque<Runnable> pending;
        public java.util.concurrent.Executor getMainExecutor() {
            return task -> {
                if (pending == null) task.run();
                else pending.add(task);
            };
        }
        public android.net.wifi.WifiManager wifi = new android.net.wifi.WifiManager();
        public <T> T getSystemService(Class<T> type) {
            if (type == android.telephony.TelephonyManager.class)
                return type.cast(new android.telephony.TelephonyManager());
            return type.cast(type == android.net.wifi.WifiManager.class ? wifi : cm);
        }
    """,
    "android.content.ContentResolver": "",
    "android.provider.Settings": """
        public static class Global {
            public static final String AIRPLANE_MODE_ON = "airplane_mode_on";
            public static int airplane;
            public static boolean denied;
            public static int getInt(android.content.ContentResolver resolver, String key, int fallback) {
                if (!AIRPLANE_MODE_ON.equals(key)) throw new AssertionError();
                if (denied) throw new SecurityException();
                return airplane < 0 ? fallback : airplane;
            }
        }
    """,
    "android.telephony.AccessNetworkConstants": "public static final int TRANSPORT_TYPE_WWAN = 1;",
    "android.telephony.SubscriptionManager": """
        public static int active = -1;
        public static final int INVALID_SUBSCRIPTION_ID = -1;
        public static Integer preferred;
        public static int getDefaultDataSubscriptionId() { return preferred == null ? active : preferred; }
        public static Runnable afterRead;
        public static int getActiveDataSubscriptionId() {
            int id = active;
            if (afterRead != null) afterRead.run();
            return id;
        }
        public static boolean isUsableSubscriptionId(int id) { return id >= 0; }
    """,
    "android.telephony.TelephonyCallback": """
        public interface ServiceStateListener { void onServiceStateChanged(ServiceState state); }
    """,
    "android.telephony.TelephonyManager": """
        public static final int INCLUDE_LOCATION_DATA_NONE = 0;
        public static TelephonyCallback.ServiceStateListener listener;
        private static java.util.concurrent.Executor executor;
        public static void dispatch(ServiceState state) {
            TelephonyCallback.ServiceStateListener target = listener;
            executor.execute(() -> target.onServiceStateChanged(state));
        }
        public static boolean denied;
        public static boolean detached;
        public static final int NETWORK_TYPE_LTE = 13, NETWORK_TYPE_NR = 20;
        private int bound = -1;
        public static int bindingDelayMs;
        public int getSubscriptionId() {
            android.os.SystemClock.now += bindingDelayMs;
            bindingDelayMs = 0;
            return detached ? -1 : bound;
        }
        public TelephonyManager createForSubscriptionId(int id) {
            TelephonyManager manager = new TelephonyManager();
            manager.bound = id;
            return manager;
        }
        public void registerTelephonyCallback(int location, java.util.concurrent.Executor ex, TelephonyCallback cb) {
            if (location != INCLUDE_LOCATION_DATA_NONE || bound < 0 || bound != SubscriptionManager.active ||
                    listener != null) throw new AssertionError("wrong binding or leaked listener");
            if (denied) throw new SecurityException();
            listener = (TelephonyCallback.ServiceStateListener) cb;
            executor = ex;
        }
        public void unregisterTelephonyCallback(TelephonyCallback cb) {
            if (listener == cb) listener = null;
        }
    """,
    "android.telephony.ServiceState": """
        public static final int STATE_POWER_OFF = 3;
        public int state;
        public int getState() { return state; }
        private final NetworkRegistrationInfo[] entries;
        public Runnable onRead;
        public ServiceState(NetworkRegistrationInfo... entries) { this.entries = entries; }
        public java.util.List<NetworkRegistrationInfo> getNetworkRegistrationInfoList() {
            if (onRead != null) onRead.run();
            return java.util.Arrays.asList(entries);
        }
    """,
    "android.telephony.NetworkRegistrationInfo": """
        public static final int DOMAIN_PS = 2;
        private final int domain, transport;
        private final boolean registered;
        public NetworkRegistrationInfo(int d, int t, boolean r) { domain = d; transport = t; registered = r; }
        public int getDomain() { return domain; }
        public int getTransportType() { return transport; }
        public int rat;
        public int getAccessNetworkTechnology() { return rat; }
        public boolean isRegistered() {
            if (android.os.Build.VERSION.SDK_INT >= 34) throw new AssertionError("legacy registration");
            return registered;
        }
    """,
    "dev.idroid.panel.Kernel": """
        static java.io.File dir;
        static java.io.File home(android.content.Context c) { return dir; }
    """,
    "android.os.SystemClock": """
        public static long now = 1000;
        public static long elapsedRealtime() { return now; }
    """,
    "dev.idroid.panel.BatteryLink": """
        static byte[] last;
        static void post(android.content.Context app, byte[] report) {
            if (android.os.Build.VERSION.SDK_INT < 34) throw new AssertionError("old Android");
            last = report;
        }
    """,
    "android.os.Looper": "public static Looper getMainLooper() { return new Looper(); }",
    "android.os.Handler": """
        public static Runnable next, expiry, withdrawal, line;
        public Handler(Looper looper) {}
        public boolean hasCallbacks(Runnable r) { return line == r; }
        public boolean post(Runnable r) { next = r; return true; }
        public boolean postDelayed(Runnable r, long ms) {
            if (ms == 2000) {
                if (line != null) throw new AssertionError("duplicate line recheck");
                line = r;
                return true;
            }
            if (ms == 5000 && withdrawal == null) {
                withdrawal = r;
                return true;
            }
            if (ms != 10000 || expiry != null) throw new AssertionError("mDNS window");
            expiry = r;
            return true;
        }
        public void removeCallbacks(Runnable r) {
            if (line == r) line = null;
            if (expiry == r) expiry = null;
            if (withdrawal == r) withdrawal = null;
        }
        public static void retry() {
            if (withdrawal == null) throw new AssertionError("no pending withdrawal");
            Runnable task = withdrawal;
            withdrawal = null;
            task.run();
        }
        public static void checkLine() {
            if (line == null) throw new AssertionError("no line recheck");
            Runnable task = line;
            line = null;
            task.run();
        }
    """,
    "android.os.FileObserver": """
        public static final int CLOSE_WRITE = 8;
        public static FileObserver current;
        public FileObserver(String path, int flags) {
            if (!path.endsWith("mdns-receive") || flags != CLOSE_WRITE) throw new AssertionError(path);
        }
        public void startWatching() { current = this; }
        public void stopWatching() { if (current == this) current = null; }
        public void onEvent(int event, String path) {}
    """,
    "android.net.wifi.WifiManager": """
        public boolean held, deny;
        public MulticastLock createMulticastLock(String tag) { return new MulticastLock(); }
        public class MulticastLock {
            public void setReferenceCounted(boolean enabled) { if (enabled) throw new AssertionError(); }
            public void acquire() {
                if (deny) throw new SecurityException();
                if (held) throw new AssertionError();
                held = true;
            }
            public void release() { if (!held) throw new AssertionError(); held = false; }
            public boolean isHeld() { return held; }
        }
    """,
    "android.os.Build": "public static class VERSION { public static int SDK_INT = Integer.getInteger(\"sdk\", 33); }",
    "android.system.Os": """
        public static int if_nametoindex(String name) {
            if (name.equals("hidden")) throw new SecurityException();
            return Integer.parseInt(name);
        }
    """,
    "android.util.Log": "public static int w(String tag, String message, Throwable cause) { return 0; }",
    "android.net.Network": "",
    "android.net.ConnectivityManager": """
        public static class NetworkCallback {
            public void onAvailable(Network n) {}
            public void onLost(Network n) {}
            public void onCapabilitiesChanged(Network n, NetworkCapabilities caps) {}
            public void onLinkPropertiesChanged(Network n, LinkProperties lp) {}
        }
        public NetworkCallback callback;
        public Network initial = new Network();
        public NetworkCapabilities caps;
        public LinkProperties links;
        public void registerDefaultNetworkCallback(NetworkCallback c) { callback = c; }
        public void unregisterNetworkCallback(NetworkCallback c) { callback = null; }
        public Network getActiveNetwork() { return initial; }
        public NetworkCapabilities getNetworkCapabilities(Network n) { return caps; }
        public LinkProperties getLinkProperties(Network n) { return links; }
    """,
    "android.net.NetworkCapabilities": """
        public static final int TRANSPORT_WIFI=1, TRANSPORT_CELLULAR=0, TRANSPORT_ETHERNET=3, TRANSPORT_VPN=4;
        public static final int NET_CAPABILITY_NOT_VPN=15, NET_CAPABILITY_NOT_METERED=11,
                                NET_CAPABILITY_TEMPORARILY_NOT_METERED=25;
        public int transport, cost;
        public boolean vpn;
        public NetworkCapabilities(int t, int c) { transport=t; cost=c; }
        public boolean hasTransport(int t) { return t==transport || (t==TRANSPORT_VPN && vpn); }
        public boolean hasCapability(int c) { return c==cost || (c==NET_CAPABILITY_NOT_VPN && !vpn); }
    """,
    "android.net.LinkAddress": """
        static java.net.InetAddress address(int last) {
            try { return java.net.InetAddress.getByAddress(new byte[]{(byte)192,0,2,(byte)last}); }
            catch (java.net.UnknownHostException e) { throw new AssertionError(e); }
        }
        public int last = 11;
        public java.net.InetAddress getAddress() { return address(last); }
        public int getPrefixLength() { return 29; }
    """,
    "android.net.IpPrefix": "public java.net.InetAddress getAddress() { return LinkAddress.address(0); }",
    "android.net.RouteInfo": """
        public boolean isDefaultRoute() { return true; }
        public IpPrefix getDestination() { return new IpPrefix(); }
        public java.net.InetAddress getGateway() { return LinkAddress.address(9); }
    """,
    "android.net.LinkProperties": """
        public String name = "7";
        public boolean routed = true, strict;
        public Runnable onDns;
        public String getInterfaceName() { return name; }
        public final LinkAddress local = new LinkAddress();
        public LinkAddress secondary;
        public java.util.List<LinkAddress> getLinkAddresses() {
            return secondary == null ? java.util.Arrays.asList(local) : java.util.Arrays.asList(local, secondary);
        }
        public java.util.List<RouteInfo> getRoutes() {
            return routed ? java.util.Arrays.asList(new RouteInfo()) : java.util.Collections.emptyList();
        }
        public java.util.List<java.net.InetAddress> getDnsServers() {
            if (onDns != null) onDns.run();
            byte[] addr = new byte[16];
            addr[0] = (byte)0xfe; addr[1] = (byte)0x80; addr[15] = 1;
            try {
                return java.util.Arrays.asList(java.net.Inet6Address.getByAddress(null, addr, 7));
            } catch (java.net.UnknownHostException e) { throw new AssertionError(e); }
        }
        public boolean isPrivateDnsActive() { return strict; }
        public String getPrivateDnsServerName() { return null; }
    """,
    "dev.idroid.panel.WifiLink": """
        static int refreshes;
        static boolean signal;
        static void refresh() {
            ++refreshes;
            if (signal && android.os.FileObserver.current != null)
                android.os.FileObserver.current.onEvent(android.os.FileObserver.CLOSE_WRITE, null);
        }
    """,
}

DRIVER = """package dev.idroid.panel;
import android.content.Context;
import android.net.*;
import android.os.FileObserver;
import android.os.Handler;
import android.provider.Settings;
import android.telephony.*;
import static android.telephony.TelephonyManager.listener;
import static android.net.NetworkCapabilities.*;
import java.nio.ByteBuffer;
import java.nio.file.*;

public class Replay {
    static final int SDK = android.os.Build.VERSION.SDK_INT;
    static Path v4, dns;
    static void expect(String step, int flags, String summary) throws Exception {
        byte[] raw = Files.readAllBytes(v4);
        if (summary.equals("no IPv4 records")) {
            if (raw.length != 0 || Files.size(dns) != 0) throw new AssertionError(step);
        } else {
            ByteBuffer b = ByteBuffer.wrap(raw);
            if (raw.length != 16 || b.getInt() != 0xc000020b || b.getInt() != 0xfffffff8 ||
                    b.getInt() != ((flags & 1) == 0 ? 0 : 0xc0000209) || b.getInt() != flags) throw new AssertionError(step);
        }
        if (!NetworkSummary.ipv4(v4.toFile()).equals(summary)) throw new AssertionError(step);
        Files.write(v4.resolveSibling(step + ".bin"), raw);
        System.out.printf("%s %08x%n", step, flags);
    }
    // Fresh JVM per case so the production lease counter and clock start alike.
    // A new lease fences the old observation but conveys no subscriber identity.
    static void ownership(String transition) throws Exception {
        SubscriptionManager.active = 1;
        PacketRegistration source = new PacketRegistration(new Context(), () -> {});
        NetworkRegistrationInfo ps = new NetworkRegistrationInfo(2, 1, true);
        ps.rat = TelephonyManager.NETWORK_TYPE_LTE;
        source.refresh();
        TelephonyManager.dispatch(new ServiceState(ps));
        int first = line(2, 1);
        System.out.write(BatteryLink.last);
        if (transition.equals("publish-expiry")) {
            // A route write/retry can outlast the registration refresh. The
            // final publication must not renew that expired observation.
            android.os.SystemClock.now += 5000;
            source.publish();
            line(0, 0);
            if (listener != null) throw new AssertionError("expired publication stayed bound");
            System.out.write(BatteryLink.last);
            return;
        }

        android.os.SystemClock.now += 200;
        if (!transition.equals("direct")) source.close();
        if (!transition.equals("same")) SubscriptionManager.active++;
        source.refresh();
        line(0, 0);
        System.out.write(BatteryLink.last);

        android.os.SystemClock.now += 200;
        if (transition.equals("rat")) ps.rat = TelephonyManager.NETWORK_TYPE_NR;
        TelephonyManager.dispatch(new ServiceState(ps));
        if (line(2, transition.equals("rat") ? 2 : 1) == first) throw new AssertionError("retained lease");
        System.out.write(BatteryLink.last);
        System.out.flush();
    }

    public static void main(String[] args) throws Exception {
        if (args.length == 2) {
            ownership(args[1]);
            return;
        }
        Path home = Paths.get(args[0]);
        Kernel.dir = home.toFile();
        v4 = home.resolve("network-v4");
        dns = home.resolve("network-dns");
        Context context = new Context();
        context.files = home.toFile();
        Network a = context.cm.initial, b = new Network();
        NetworkCapabilities wifi = new NetworkCapabilities(TRANSPORT_WIFI, NET_CAPABILITY_NOT_METERED);
        NetworkCapabilities cell = new NetworkCapabilities(TRANSPORT_CELLULAR, -1);
        context.cm.caps = wifi;
        context.cm.links = new LinkProperties();
        NetworkLink.start(context, home.toFile());
        ConnectivityManager.NetworkCallback cb = context.cm.callback;
        expect("wifi", 0x0727, "via gateway");
        if (FileObserver.current != null) throw new AssertionError("background");
        NetworkLink.panel(context);
        FileObserver observer = FileObserver.current;
        if (observer == null || context.wifi.held) throw new AssertionError("idle Wi-Fi");
        observer.onEvent(FileObserver.CLOSE_WRITE, null);
        Handler.next.run();
        if (!context.wifi.held) throw new AssertionError("no multicast window");
        observer.onEvent(FileObserver.CLOSE_WRITE, null);
        Handler.next.run();
        Runnable expiry = Handler.expiry;
        Handler.expiry = null;
        expiry.run();
        if (context.wifi.held) throw new AssertionError("expiry");
        observer.onEvent(FileObserver.CLOSE_WRITE, null);
        Handler.next.run();
        observer.onEvent(FileObserver.CLOSE_WRITE, null);
        NetworkLink.panel(null);
        Handler.next.run();
        if (context.wifi.held || FileObserver.current != null || Handler.expiry != null)
            throw new AssertionError("paused with a queued hint");
        Path signal = home.resolve("mdns-receive");
        Path old = Files.createLink(home.resolve("held-open"), signal);
        NetworkLink.panel(context);
        if (Files.isSameFile(signal, old)) throw new AssertionError("reused pre-pause inode");
        LinkProperties changed = new LinkProperties();
        for (int i = 0; i < 2; i++) {
            FileObserver previous = FileObserver.current;
            previous.onEvent(FileObserver.CLOSE_WRITE, null);
            if (i == 0) changed.local.last = 12;
            else changed.name = "13";
            cb.onLinkPropertiesChanged(a, changed);
            Handler.next.run();
            if (context.wifi.held || previous == FileObserver.current)
                throw new AssertionError("queued hint survived Wi-Fi route change " + i);
        }
        FileObserver unchanged = FileObserver.current;
        // A duplicate callback must not depend on being able to write a new
        // resolver file. A policy change still has to withdraw the old list.
        Path previousDns = Files.createLink(home.resolve("previous-dns"), dns);
        Path dnsTmp = Files.createDirectory(home.resolve("network-dns.tmp"));
        cb.onLinkPropertiesChanged(a, changed);
        if (FileObserver.current != unchanged) throw new AssertionError("unnecessary rearm");
        if (!Files.exists(dns) || !Files.isSameFile(previousDns, dns))
            throw new AssertionError("duplicate callback lost published DNS");
        changed.strict = true;
        cb.onLinkPropertiesChanged(a, changed);
        if (!Files.exists(dns) || Files.size(dns) != 0)
            throw new AssertionError("lost Private DNS marker after cleanup");
        Files.delete(dns);
        cb.onLinkPropertiesChanged(a, changed);
        if (Files.size(dns) != 0) throw new AssertionError("missing Private DNS marker");
        changed.strict = false;
        cb.onLinkPropertiesChanged(a, changed);
        byte[] expectedDns = Files.readAllBytes(previousDns);
        Files.write(dns, new byte[expectedDns.length]);
        cb.onLinkPropertiesChanged(a, changed);
        if (!java.util.Arrays.equals(expectedDns, Files.readAllBytes(dns)))
            throw new AssertionError("same-size stale DNS not repaired");
        Files.createDirectory(dnsTmp);
        Path busy = Files.createFile(dnsTmp.resolve("busy"));
        changed.strict = true;
        cb.onLinkPropertiesChanged(a, changed);
        if (Files.exists(dns) && Files.size(dns) != 0) throw new AssertionError("stale DNS");
        Files.delete(busy);
        Files.delete(dnsTmp);
        changed.strict = false;
        cb.onLinkPropertiesChanged(a, changed);
        context.wifi.deny = true;
        FileObserver.current.onEvent(FileObserver.CLOSE_WRITE, null);
        Handler.next.run();
        if (FileObserver.current != null || context.wifi.held) throw new AssertionError("denial");
        context.wifi.deny = false;
        cb.onLinkPropertiesChanged(a, changed);
        if (FileObserver.current == null || context.wifi.held) throw new AssertionError("rearm after denial");
        FileObserver.current.onEvent(FileObserver.CLOSE_WRITE, null);
        Handler.next.run();
        if (Files.size(dns) == 0) throw new AssertionError("DNS missing");
        cb.onAvailable(b);
        cb.onCapabilitiesChanged(b, cell);
        cb.onLost(a);
        cb.onLinkPropertiesChanged(a, context.cm.links);
        expect("pending", 0, "no IPv4 records");
        LinkProperties link = new LinkProperties();
        link.strict = true;
        cb.onLinkPropertiesChanged(b, link);
        cb.onCapabilitiesChanged(a, wifi);
        cb.onLost(a);
        expect("mobile", 0x076d, "via gateway");
        if (context.wifi.held || FileObserver.current != null) throw new AssertionError("cellular");
        int before = WifiLink.refreshes;
        cb.onCapabilitiesChanged(b, cell);
        if (WifiLink.refreshes != before) throw new AssertionError("duplicate");
        cb.onCapabilitiesChanged(b, new NetworkCapabilities(TRANSPORT_CELLULAR, NET_CAPABILITY_NOT_METERED));
        expect("unmetered", 0x072d, "via gateway");
        cb.onCapabilitiesChanged(b, cell);
        cb.onCapabilitiesChanged(b, new NetworkCapabilities(TRANSPORT_CELLULAR, NET_CAPABILITY_TEMPORARILY_NOT_METERED));
        expect("temporary", 0x072d, "via gateway");
        android.os.Build.VERSION.SDK_INT = 29;
        cb.onCapabilitiesChanged(b, new NetworkCapabilities(TRANSPORT_CELLULAR, NET_CAPABILITY_TEMPORARILY_NOT_METERED));
        expect("api29", 0x076d, "via gateway");
        android.os.Build.VERSION.SDK_INT = SDK;
        cb.onCapabilitiesChanged(b, new NetworkCapabilities(TRANSPORT_WIFI, -1));
        expect("metered-wifi", 0x0767, "via gateway");
        NetworkCapabilities vpn = new NetworkCapabilities(TRANSPORT_WIFI, -1);
        vpn.vpn = true;
        cb.onCapabilitiesChanged(b, vpn);
        expect("vpn", 0x0765, "via gateway");
        if (FileObserver.current != null) throw new AssertionError("VPN");
        if (Files.size(dns) != 0) throw new AssertionError("Private DNS");
        cb.onCapabilitiesChanged(b, new NetworkCapabilities(TRANSPORT_ETHERNET, NET_CAPABILITY_NOT_METERED));
        expect("ethernet", 0x0735, "via gateway");
        cb.onAvailable(a);
        cb.onLinkPropertiesChanged(a, context.cm.links);
        expect("properties-first", 0x0701, "via gateway");
        Handler.next = null;
        WifiLink.signal = true;
        cb.onCapabilitiesChanged(a, wifi);
        WifiLink.signal = false;
        expect("return", 0x0727, "via gateway");
        if (FileObserver.current == null || context.wifi.held) throw new AssertionError("stale hint");
        if (Handler.next == null) throw new AssertionError("missed hint on route publication");
        Handler.next.run();
        if (!context.wifi.held) throw new AssertionError("first hint");
        java.util.List<String> servers = Files.readAllLines(dns);
        if (servers.size() != 1 || !servers.get(0).endsWith("%7"))
            throw new AssertionError("DNS scope not restored");
        link = new LinkProperties();
        link.name = "hidden";
        cb.onLinkPropertiesChanged(a, link);
        expect("hidden", 0x27, "via gateway");
        link = new LinkProperties();
        link.name = null;
        link.routed = false;
        cb.onLinkPropertiesChanged(a, link);
        expect("no-default", 0x26, "none");
        if (FileObserver.current != null) throw new AssertionError("no default");
        cb.onLost(a);
        cb.onCapabilitiesChanged(a, wifi);
        cb.onLinkPropertiesChanged(a, link);
        expect("offline", 0, "no IPv4 records");
        cb.onAvailable(b);
        cb.onCapabilitiesChanged(b, cell);
        cb.onLinkPropertiesChanged(b, context.cm.links);
        expect("reconnected", 0x076d, "via gateway");
        NetworkLink.start(context, home.toFile());
        if (cb != context.cm.callback) throw new AssertionError("duplicate subscription");
        registration(context, cb, b, cell);
    }

    static int line(int ps, int rat) {
        byte[] raw = BatteryLink.last;
        if (raw == null || raw.length != 20) throw new AssertionError("missing phone service");
        ByteBuffer b = ByteBuffer.wrap(raw).order(java.nio.ByteOrder.LITTLE_ENDIAN);
        if (b.getInt() != 0x53504449 || b.getLong() != android.os.SystemClock.now)
            throw new AssertionError("tag or lease");
        int generation = b.getInt();
        if ((generation != 0) != (ps != 0) || b.getShort() != ps || b.getShort() != rat)
            throw new AssertionError("wrong service");
        return generation;
    }

    static void registration(Context context, ConnectivityManager.NetworkCallback cb,
                             Network network, NetworkCapabilities cell) throws Exception {
        if (listener != null) throw new AssertionError("no active data subscription");
        SubscriptionManager.active = 1;
        TelephonyManager.denied = true;
        cb.onCapabilitiesChanged(network, cell);
        expect("denied", 0x076d, "via gateway");
        TelephonyManager.denied = false;
        cb.onCapabilitiesChanged(network, cell);
        NetworkRegistrationInfo ps = new NetworkRegistrationInfo(2, 1, true);
        ServiceState registered = new ServiceState(ps);
        Path savedDns = Files.createLink(v4.resolveSibling("original-dns"), dns);
        int refreshes = WifiLink.refreshes;
        Path blocked = Files.createDirectory(v4.resolveSibling("network-v4.tmp"));
        listener.onServiceStateChanged(registered);
        expect("failed-publication", 0x076d, "via gateway");
        Files.deleteIfExists(blocked);
        listener.onServiceStateChanged(registered);
        expect("registered", 0x07ed, "via gateway");
        Path saved = Files.createLink(v4.resolveSibling("original-cell"), v4);
        listener.onServiceStateChanged(registered);
        if (!Files.isSameFile(saved, v4)) throw new AssertionError("duplicate evidence");
        listener.onServiceStateChanged(new ServiceState(new NetworkRegistrationInfo(2, 1, false)));
        expect("withdrawn", 0x076d, "via gateway");
        listener.onServiceStateChanged(registered);
        expect("restored", 0x07ed, "via gateway");
        // The default route and active ID can outlive the binding. Do not
        // preserve a previous positive or let a queued callback restore it.
        TelephonyCallback.ServiceStateListener oldWatch = listener;
        TelephonyManager.detached = true;
        cb.onCapabilitiesChanged(network, cell);
        expect("detached", 0x076d, "via gateway");
        cb.onCapabilitiesChanged(network, cell);  // No fresh binding available yet.
        if (listener != null) throw new AssertionError("detached manager");
        TelephonyManager.detached = false;
        cb.onCapabilitiesChanged(network, cell);
        oldWatch.onServiceStateChanged(registered);
        expect("old-watch", 0x076d, "via gateway");
        listener.onServiceStateChanged(registered);
        expect("rebound", 0x07ed, "via gateway");

        int oldLine = SDK >= 34 ? line(2, 0) : 0;
        // A temporary data switch can preserve the default network, preferred
        // SIM and the previous SIM's service state. Only the active owner counts.
        oldWatch = listener;
        SubscriptionManager.preferred = 1;
        SubscriptionManager.active = 2;
        Handler.checkLine();
        expect("silent-switch", 0x076d, "via gateway");
        if (listener == null || listener == oldWatch) throw new AssertionError("missed active line");
        oldWatch.onServiceStateChanged(registered);
        expect("active-retired", 0x076d, "via gateway");
        if (SDK >= 34) line(0, 0);
        listener.onServiceStateChanged(registered);
        if (SDK >= 34 && oldLine == line(2, 0)) throw new AssertionError("reused retired lease");
        expect("active-bound", 0x07ed, "via gateway");
        Path stable = Files.createLink(v4.resolveSibling("stable-active"), v4);
        oldWatch = listener;
        Handler.checkLine();
        if (listener != oldWatch || !Files.isSameFile(stable, v4))
            throw new AssertionError("recheck replaced stable watch or route");
        SubscriptionManager.active = -1;
        Handler.checkLine();
        expect("active-gone", 0x076d, "via gateway");
        if (listener != null) throw new AssertionError("retained old line");
        SubscriptionManager.preferred = null;
        SubscriptionManager.active = 1;
        Handler.checkLine();
        listener.onServiceStateChanged(registered);
        oldWatch = listener;
        ServiceState revoked = new ServiceState(ps);
        revoked.onRead = () -> { throw new SecurityException(); };
        oldWatch.onServiceStateChanged(revoked);
        oldWatch.onServiceStateChanged(registered);
        expect("revoked-watch", 0x076d, "via gateway");
        if (SDK >= 34) line(0, 0);
        if (listener != null) throw new AssertionError("revoked watch still bound");
        Handler.checkLine();
        listener.onServiceStateChanged(registered);
        Settings.Global.denied = true;
        Handler.checkLine();
        expect("silent-denial", 0x076d, "via gateway");
        Settings.Global.denied = false;
        Handler.checkLine();
        listener.onServiceStateChanged(registered);
        expect("silent-recovery", 0x07ed, "via gateway");

        // A radio-off callback may be delayed. Require a fresh sample
        // after airplane mode or an unreadable setting, even on the same ID.
        for (int mode : new int[] {1, -1, 0}) {
            oldWatch = listener;
            Settings.Global.airplane = mode;
            Settings.Global.denied = mode == 0;
            oldWatch.onServiceStateChanged(registered);
            expect("flight-withdraw-" + mode, 0x076d, "via gateway");
            if (listener != null) throw new AssertionError("watch survived withdrawal");
            Settings.Global.airplane = 0;
            Settings.Global.denied = false;
            cb.onCapabilitiesChanged(network, cell);
            oldWatch.onServiceStateChanged(registered);
            expect("flight-stale-" + mode, 0x076d, "via gateway");
            listener.onServiceStateChanged(registered);
            expect("flight-recover-" + mode, 0x07ed, "via gateway");
        }
        // A powered-down radio cannot corroborate a lingering WWAN entry.
        ServiceState off = new ServiceState(ps);
        off.state = ServiceState.STATE_POWER_OFF;
        listener.onServiceStateChanged(off);
        expect("radio-off", 0x076d, "via gateway");
        Files.createDirectory(blocked);
        Path blockedRecovery = Files.createFile(blocked.resolve("recovery"));
        listener.onServiceStateChanged(registered);
        expect("radio-recovery-blocked", 0x076d, "via gateway");
        Handler.retry();
        Files.delete(blockedRecovery);
        Files.delete(blocked);
        Handler.retry();  // No additional service or route callback.
        expect("radio-recovered", 0x07ed, "via gateway");
        if (Handler.withdrawal != null) throw new AssertionError("recovery timer still active");

        listener.onServiceStateChanged(off);
        Files.createDirectory(blocked);
        listener.onServiceStateChanged(registered);
        Files.deleteIfExists(blocked);
        SubscriptionManager.active++;
        Handler.retry();  // Never publish a success belonging to the old subscription.
        expect("radio-retry-switched", 0x076d, "via gateway");
        if (Handler.withdrawal != null) throw new AssertionError("replayed stale recovery");
        SubscriptionManager.active--;
        cb.onCapabilitiesChanged(network, cell);
        listener.onServiceStateChanged(registered);
        expect("radio-retry-fresh", 0x07ed, "via gateway");
        listener.onServiceStateChanged(new ServiceState(ps, ps));
        expect("ambiguous", 0x076d, "via gateway");
        listener.onServiceStateChanged(registered);
        listener.onServiceStateChanged(new ServiceState(new NetworkRegistrationInfo(1, 1, true),
                new NetworkRegistrationInfo(2, 2, true)));
        expect("voice-and-wlan", 0x076d, "via gateway");
        listener.onServiceStateChanged(registered);
        listener.onServiceStateChanged(null);
        expect("missing", 0x076d, "via gateway");
        if (!Files.isSameFile(savedDns, dns) || WifiLink.refreshes != refreshes)
            throw new AssertionError("PS callback changed DNS or refreshed Wi-Fi");

        // Losing the line after the callback checked it must not commit a
        // stale positive on the PS-only path, even with no next route event.
        SubscriptionManager.afterRead = () -> SubscriptionManager.active = -1;
        listener.onServiceStateChanged(registered);
        SubscriptionManager.afterRead = null;
        expect("line-lost-before-ps-rename", 0x076d, "via gateway");
        if (listener != null) throw new AssertionError("published without a line");
        SubscriptionManager.active = 1;
        cb.onCapabilitiesChanged(network, cell);
        TelephonyCallback.ServiceStateListener retired = listener;
        listener.onServiceStateChanged(registered);
        SubscriptionManager.active = 2;
        retired.onServiceStateChanged(registered);
        expect("switched-before-route", 0x076d, "via gateway");
        listener.onServiceStateChanged(registered);
        SubscriptionManager.active = 1;
        cb.onCapabilitiesChanged(network, cell);
        retired.onServiceStateChanged(registered);
        expect("late-after-aba", 0x076d, "via gateway");
        listener.onServiceStateChanged(registered);
        expect("new-binding", 0x07ed, "via gateway");
        // Android can switch subscriptions while the old callback is being read.
        // No new route or callback is needed to withdraw its positive bit.
        retired = listener;
        ServiceState switching = new ServiceState(ps);
        switching.onRead = () -> SubscriptionManager.active = 2;
        retired.onServiceStateChanged(switching);
        expect("switched-during-read", 0x076d, "via gateway");
        if (listener == null || listener == retired) throw new AssertionError("stale data subscription");
        retired.onServiceStateChanged(registered);
        expect("retired-after-read", 0x076d, "via gateway");
        listener.onServiceStateChanged(registered);
        expect("fresh-after-switch", 0x07ed, "via gateway");
        switching.onRead = () -> SubscriptionManager.active = -1;
        listener.onServiceStateChanged(switching);
        expect("lost-during-read", 0x076d, "via gateway");
        if (listener != null) throw new AssertionError("listener survived subscription loss");
        SubscriptionManager.active = 1;
        cb.onCapabilitiesChanged(network, cell);
        listener.onServiceStateChanged(registered);
        expect("rebound-after-loss", 0x07ed, "via gateway");
        if (!Files.isSameFile(savedDns, dns) || WifiLink.refreshes != refreshes)
            throw new AssertionError("rebind touched DNS or Wi-Fi");
        NetworkLink.panel(null);
        expect("paused", 0x076d, "via gateway");
        if (listener != null || Handler.line != null) throw new AssertionError("background");
        // The iPad panel may resume before boot switches the route writer.
        Kernel.dir = v4.getParent().resolve("pad").toFile();
        NetworkLink.panel(context);
        if (listener != null) throw new AssertionError("iPad resumed the old phone listener");
        retired.onServiceStateChanged(registered);
        expect("pad-before-boot", 0x076d, "via gateway");
        NetworkLink.panel(null);
        Kernel.dir = v4.getParent().toFile();
        android.os.Build.VERSION.SDK_INT = 32;
        NetworkLink.panel(context);
        if (listener != null) throw new AssertionError("old Android");
        android.os.Build.VERSION.SDK_INT = SDK;
        NetworkLink.panel(context);
        listener.onServiceStateChanged(registered);
        expect("before-pause-fault", 0x07ed, "via gateway");
        // Cleanup removes this obstacle. Pause is the last callback: there
        // need not be a second panel or telephony event to retry withdrawal.
        Files.createDirectory(blocked);
        NetworkLink.panel(null);
        expect("pause-retried", 0x076d, "via gateway");
        if (listener != null) throw new AssertionError("listener survived pause fault");

        // A nonempty directory keeps staging unavailable. Preserve the last
        // complete route; on recovery retire its bit before any new sample.
        NetworkLink.panel(context);
        retired = listener;
        retired.onServiceStateChanged(registered);
        Files.createDirectory(blocked);
        Path busy = Files.createFile(blocked.resolve("busy"));
        NetworkLink.panel(null);
        if (listener != null || !Files.exists(busy)) throw new AssertionError("persistent pause fault");
        expect("blocked-last-publication", 0x07ed, "via gateway");
        Handler.retry();  // Storage is still blocked, and the panel stays paused.
        Files.delete(busy);
        Files.delete(blocked);
        Handler.retry();
        expect("paused-storage-recovered", 0x076d, "via gateway");
        if (listener != null || Handler.withdrawal != null) throw new AssertionError("retry still active");
        NetworkLink.panel(context);
        retired.onServiceStateChanged(registered);
        expect("pause-recovered", 0x076d, "via gateway");
        if (!Files.isSameFile(savedDns, dns) || WifiLink.refreshes != refreshes)
            throw new AssertionError("pause fault touched DNS or Wi-Fi");
        listener.onServiceStateChanged(registered);
        expect("fresh-after-recovery", 0x07ed, "via gateway");
        Files.createDirectory(blocked);
        busy = Files.createFile(blocked.resolve("busy"));
        NetworkLink.panel(null);
        Runnable stale = Handler.withdrawal;
        Files.delete(busy);
        Files.delete(blocked);
        cb.onLinkPropertiesChanged(network, new LinkProperties());
        if (stale == null || Handler.withdrawal != null) throw new AssertionError("stale retry");
        NetworkLink.panel(context);
        listener.onServiceStateChanged(registered);
        stale.run();
        expect("newer-route-kept", 0x07ed, "via gateway");

        // A route change can lose both the full write and its fallback unlink.
        // Simulate an unremovable target, then expose the old file again.
        Files.createDirectory(blocked);
        Path last = Files.move(v4, v4.resolveSibling("saved-route"));
        Files.createDirectory(v4);
        Path obstacle = Files.createFile(v4.resolve("busy"));
        cb.onLinkPropertiesChanged(network, new LinkProperties());
        Files.delete(obstacle);
        Files.delete(v4);
        Files.move(last, v4);
        Handler.retry();
        if (Files.exists(v4)) throw new AssertionError("old route survived failed full update");
        cb.onLinkPropertiesChanged(network, new LinkProperties());
        listener.onServiceStateChanged(registered);
        expect("after-full-retry", 0x07ed, "via gateway");
        // A failed withdrawal leaves the last positive on disk. The old
        // line can recover and disappear again before the pending retry.
        Files.createDirectory(blocked);
        busy = Files.createFile(blocked.resolve("busy"));
        listener.onServiceStateChanged(null);
        listener.onServiceStateChanged(registered);
        Files.delete(busy);
        Files.delete(blocked);
        SubscriptionManager.active = -1;
        Handler.retry();
        expect("line-lost-before-retry", 0x076d, "via gateway");
        if (listener != null) throw new AssertionError("retry kept a lost line");
        SubscriptionManager.active = 1;
        cb.onCapabilitiesChanged(network, cell);
        listener.onServiceStateChanged(registered);
        retired = listener;
        NetworkCapabilities vpn = new NetworkCapabilities(TRANSPORT_CELLULAR, -1);
        vpn.vpn = true;
        cb.onCapabilitiesChanged(network, vpn);
        retired.onServiceStateChanged(registered);
        expect("overlaid-vpn", 0x0765, "via gateway");
        if (SDK < 34 && (listener != null || Handler.line != null)) throw new AssertionError("VPN");
        cb.onCapabilitiesChanged(network, cell);
        LinkProperties two = new LinkProperties();
        two.secondary = new LinkAddress();
        two.secondary.last = 14;
        cb.onLinkPropertiesChanged(network, two);
        listener.onServiceStateChanged(registered);
        ByteBuffer both = ByteBuffer.wrap(Files.readAllBytes(v4));
        if (both.getInt(12) != 0x07ed || both.getInt(28) != 0x07ed) throw new AssertionError("second address");
        // Same default Network, addresses and cost. Only the active line
        // changes while DNS is prepared, before the route wakes the guest.
        retired = listener;
        two.onDns = () -> SubscriptionManager.active = 2;
        cb.onLinkPropertiesChanged(network, two);
        two.onDns = null;
        both = ByteBuffer.wrap(Files.readAllBytes(v4));
        if (both.getInt(12) != 0x076d || both.getInt(28) != 0x076d ||
                listener == null || listener == retired) throw new AssertionError("line changed before rename");
        retired.onServiceStateChanged(registered);
        if (!java.util.Arrays.equals(both.array(), Files.readAllBytes(v4)))
            throw new AssertionError("retired line republished");
        listener.onServiceStateChanged(registered);
        both = ByteBuffer.wrap(Files.readAllBytes(v4));
        if (both.getInt(12) != 0x07ed || both.getInt(28) != 0x07ed) throw new AssertionError("new line");
        two.onDns = () -> Settings.Global.airplane = 1;
        cb.onLinkPropertiesChanged(network, two);
        two.onDns = null;
        both = ByteBuffer.wrap(Files.readAllBytes(v4));
        if (listener != null || both.getInt(12) != 0x076d || both.getInt(28) != 0x076d)
            throw new AssertionError("flight before rename");
        Settings.Global.airplane = 0;
        SubscriptionManager.active = -1;
        cb.onCapabilitiesChanged(network, cell);
        both = ByteBuffer.wrap(Files.readAllBytes(v4));
        if (listener != null || both.getInt(12) != 0x076d || both.getInt(28) != 0x076d)
            throw new AssertionError("no subscription");
        SubscriptionManager.active = 2;
        cb.onCapabilitiesChanged(network, cell);
        if (listener == null) throw new AssertionError("did not rebind");
        // A main-loop timer may already have been dequeued when the
        // connectivity thread replaces a route and arms a new check.
        Runnable inFlight = Handler.line;
        Handler.line = null;
        cb.onCapabilitiesChanged(network, new NetworkCapabilities(TRANSPORT_ETHERNET, -1));
        cb.onCapabilitiesChanged(network, cell);
        inFlight.run();
        Handler.checkLine();
        cb.onLost(network);
        expect("lost", 0, "no IPv4 records");
        if (SDK >= 34) {
            // Voice service, en0 and the active data subscription are independent.
            ps.rat = TelephonyManager.NETWORK_TYPE_NR;
            listener.onServiceStateChanged(registered);
            int owner = line(2, 2);
            cb.onAvailable(network);
            cb.onCapabilitiesChanged(network, new NetworkCapabilities(TRANSPORT_WIFI, NET_CAPABILITY_NOT_METERED));
            cb.onLinkPropertiesChanged(network, context.cm.links);
            Path snapshot = Files.createLink(v4.resolveSibling("wifi-control"), v4);
            android.os.SystemClock.now += 2000;
            Handler.checkLine();
            if (owner != line(2, 2)) throw new AssertionError("Wi-Fi replaced data line");
            // Wi-Fi has no cellular route rename to recheck ownership. A switch
            // during either a callback or a heartbeat must withdraw the old IDPS.
            for (boolean heartbeat : new boolean[] {false, true}) {
                android.os.SystemClock.now += 2000;
                retired = listener;
                SubscriptionManager.afterRead = () -> {
                    SubscriptionManager.afterRead = null;
                    SubscriptionManager.active++;
                };
                if (heartbeat) Handler.checkLine();
                else retired.onServiceStateChanged(registered);
                line(0, 0);
                retired.onServiceStateChanged(registered);
                Handler.checkLine();
                line(0, 0);
                listener.onServiceStateChanged(registered);
                int rebound = line(2, 2);
                if (owner == rebound) throw new AssertionError("old owner after mid-check switch");
                owner = rebound;
            }
            retired = listener;
            SubscriptionManager.active++;
            Handler.checkLine();
            retired.onServiceStateChanged(registered);
            line(0, 0);
            listener.onServiceStateChanged(registered);
            if (owner == line(2, 2)) throw new AssertionError("same RAT, different line");
            owner = line(2, 2);
            ps.rat = TelephonyManager.NETWORK_TYPE_LTE;
            listener.onServiceStateChanged(registered);
            if (line(2, 1) != owner) throw new AssertionError("RAT switch changed line");
            NetworkRegistrationInfo no = new NetworkRegistrationInfo(2, 1, false);
            no.rat = TelephonyManager.NETWORK_TYPE_NR;
            listener.onServiceStateChanged(new ServiceState(no));
            if (line(1, 0) == owner) throw new AssertionError("retained positive lease");
            listener.onServiceStateChanged(registered);
            // A lease can expire while checking the pinned manager, not
            // just before the timer starts. Require a new radio callback.
            for (int delay : new int[] {0, 5000}) {
                owner = line(2, 1);
                android.os.SystemClock.now += 5000 - delay;
                TelephonyManager.bindingDelayMs = delay;
                retired = listener;
                Handler.checkLine();
                retired.onServiceStateChanged(registered);
                line(0, 0);
                listener.onServiceStateChanged(registered);
                if (owner == line(2, 1)) throw new AssertionError("resurrected expired watch");
            }
            owner = line(2, 1);
            listener.onServiceStateChanged(new ServiceState(ps, ps));
            line(0, 0);
            listener.onServiceStateChanged(registered);
            if (line(2, 1) == owner) throw new AssertionError("reused invalidated lease");
            retired = listener;
            NetworkLink.lineDisconnected();
            retired.onServiceStateChanged(registered);
            line(0, 0);
            Handler.checkLine();
            line(0, 0);
            // No prior lease exists on reconnect. Even the first callback
            // must finish reading the state and checking ownership in time.
            for (int delay : new int[] {0, 2500, 5000}) {
                byte[] withdrawal = BatteryLink.last;
                retired = listener;
                registered.onRead = () -> android.os.SystemClock.now += 5000 - delay;
                TelephonyManager.bindingDelayMs = delay;
                retired.onServiceStateChanged(registered);
                registered.onRead = null;
                if (withdrawal != BatteryLink.last) throw new AssertionError("published stale first callback");
                Handler.checkLine();
                if (listener == null || listener == retired) throw new AssertionError("did not rebind");
                retired.onServiceStateChanged(registered);
                if (withdrawal != BatteryLink.last) throw new AssertionError("replayed old callback");
            }
            // Include time waiting on the main looper. An old queued event
            // must neither publish nor retire a replacement listener.
            context.pending = new java.util.ArrayDeque<>();
            for (int queued : new int[] {5000, 2500}) {
                byte[] withdrawal = BatteryLink.last;
                retired = listener;
                TelephonyManager.dispatch(registered);
                android.os.SystemClock.now += queued;
                TelephonyManager.dispatch(registered);
                TelephonyManager.bindingDelayMs = 5000 - queued;
                context.pending.remove().run();
                if (withdrawal != BatteryLink.last) throw new AssertionError("published queued callback");
                Handler.checkLine();
                if (listener == null || listener == retired) throw new AssertionError("queued rebind");
                TelephonyCallback.ServiceStateListener replacement = listener;
                context.pending.remove().run();
                if (replacement != listener || withdrawal != BatteryLink.last)
                    throw new AssertionError("old queue affected replacement");
            }
            TelephonyManager.dispatch(registered);
            android.os.SystemClock.now += 4999;
            context.pending.remove().run();
            context.pending = null;
            owner = line(2, 1);
            TelephonyManager.bindingDelayMs = 4999;
            listener.onServiceStateChanged(registered);
            if (owner != line(2, 1)) throw new AssertionError("retired fresh callback");
            if (!Files.isSameFile(snapshot, v4)) throw new AssertionError("rewrote Wi-Fi");
            retired = listener;
            NetworkLink.panel(null);
            retired.onServiceStateChanged(registered);
            line(0, 0);
            NetworkLink.panel(context);
            line(0, 0);
            listener.onServiceStateChanged(registered);
            line(2, 1);
            NetworkLink.panel(null);
        }
        if (listener != null || Handler.line != null) throw new AssertionError("inactive panel");
    }
}
"""


def replay(folder, sdk):
    registration = "android.telephony.NetworkRegistrationInfo"
    for qualified, body in STUBS.items():
        package, name = qualified.rsplit(".", 1)
        if qualified == registration:
            body += "public boolean isNetworkRegistered() { return registered; }"
        (folder / (name + ".java")).write_text(f"package {package}; public class {name} {{{body}}}\n")
    (folder / "Replay.java").write_text(DRIVER)
    subprocess.run(["javac", "--release", "8", "-Xlint:-options", "-d", folder, *folder.glob("*.java"),
                    PANEL / "NetworkLink.java", PANEL / "NetworkSummary.java", PANEL / "MdnsWindow.java",
                    PANEL / "PacketRegistration.java", PANEL / "PacketLine.java"], check=True)
    if sdk == 34:
        def trace(transition):
            return subprocess.check_output(["java", "-Dsdk=34", "-cp", folder, "dev.idroid.panel.Replay",
                                            folder, transition])

        same = trace("same")
        if len(same) != 60 or same != trace("other") or same != trace("direct"):
            raise AssertionError("same-RAT reacquisition leaked a stable line distinction")
        expired = trace("publish-expiry")
        if len(expired) != 40 or expired[:20] != same[:20] or expired[32:] != bytes(8):
            raise AssertionError("expired final publication renewed a stale line")
        changed = trace("rat")
        if same[:-2] != changed[:-2] or same == changed:
            raise AssertionError("radio technology control")
        print("IDPS: 60 identical bytes on reattach and same-RAT switch, different RAT detected")
    if sdk == 33:
        # Compile against the modern SDK, then run with the actual API 33 method set.
        source = folder / "NetworkRegistrationInfo.java"
        source.write_text("package android.telephony; public class NetworkRegistrationInfo {"
                          + STUBS[registration] + "}")
        subprocess.run(["javac", "--release", "8", "-Xlint:-options", "-cp", folder,
                        "-d", folder, source], check=True)
    subprocess.run(["java", f"-Dsdk={sdk}", "-Djava.net.preferIPv4Stack=true", "-cp", folder, "dev.idroid.panel.Replay", folder],
                   check=True)


class NetworkLinkTest(unittest.TestCase):
    def test_handover(self):
        for sdk in (33, 34):
            with self.subTest(sdk=sdk), tempfile.TemporaryDirectory() as tmp:
                replay(Path(tmp), sdk)


if __name__ == "__main__":
    unittest.main()
