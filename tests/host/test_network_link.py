# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the real NetworkLink with a host fixture for Android callback order."""
from pathlib import Path
import subprocess
import tempfile
import unittest

PANEL = Path(__file__).resolve().parents[2] / "app/src/dev/idroid/panel"

# Keep these outside the app source path. Only the platform and the Wi-Fi
# refresh notification are substituted. The files and their renames are real.
STUBS = {
    "android.content.Context": """
        public final android.net.ConnectivityManager cm = new android.net.ConnectivityManager();
        public Context getApplicationContext() { return this; }
        public android.net.wifi.WifiManager wifi = new android.net.wifi.WifiManager();
        public <T> T getSystemService(Class<T> type) {
            return type.cast(type == android.net.wifi.WifiManager.class ? wifi : cm);
        }
    """,
    "dev.idroid.panel.Kernel": """
        static java.io.File dir;
        static java.io.File home(android.content.Context c) { return dir; }
    """,
    "android.os.Looper": "public static Looper getMainLooper() { return new Looper(); }",
    "android.os.Handler": """
        public static Runnable next, expiry;
        public Handler(Looper looper) {}
        public boolean post(Runnable r) { next = r; return true; }
        public boolean postDelayed(Runnable r, long ms) {
            if (ms != 10000 || expiry != null) throw new AssertionError("mDNS window");
            expiry = r;
            return true;
        }
        public void removeCallbacks(Runnable r) { if (expiry == r) expiry = null; }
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
    "android.os.Build": "public static class VERSION { public static int SDK_INT = 33; }",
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
        public String getInterfaceName() { return name; }
        public final LinkAddress local = new LinkAddress();
        public java.util.List<LinkAddress> getLinkAddresses() { return java.util.Arrays.asList(local); }
        public java.util.List<RouteInfo> getRoutes() {
            return routed ? java.util.Arrays.asList(new RouteInfo()) : java.util.Collections.emptyList();
        }
        public java.util.List<java.net.InetAddress> getDnsServers() {
            return java.util.Arrays.asList(java.net.InetAddress.getLoopbackAddress());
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
import static android.net.NetworkCapabilities.*;
import java.nio.ByteBuffer;
import java.nio.file.*;

public class Replay {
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
    public static void main(String[] args) throws Exception {
        Path home = Paths.get(args[0]);
        Kernel.dir = home.toFile();
        v4 = home.resolve("network-v4");
        dns = home.resolve("network-dns");
        Context context = new Context();
        Network a = context.cm.initial, b = new Network();
        NetworkCapabilities wifi = new NetworkCapabilities(TRANSPORT_WIFI, NET_CAPABILITY_NOT_METERED);
        NetworkCapabilities cell = new NetworkCapabilities(TRANSPORT_CELLULAR, -1);
        context.cm.caps = wifi;
        context.cm.links = new LinkProperties();
        NetworkLink.start(context, home.toFile());
        ConnectivityManager.NetworkCallback cb = context.cm.callback;
        expect("wifi", 0x0727, "via gateway");
        if (FileObserver.current != null) throw new AssertionError("background");
        NetworkLink.mdnsPanel(context);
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
        NetworkLink.mdnsPanel(null);
        Handler.next.run();
        if (context.wifi.held || FileObserver.current != null || Handler.expiry != null)
            throw new AssertionError("paused with a queued hint");
        Path signal = home.resolve("mdns-receive");
        Path old = Files.createLink(home.resolve("held-open"), signal);
        NetworkLink.mdnsPanel(context);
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
        android.os.Build.VERSION.SDK_INT = 33;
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
        if (Files.size(dns) == 0) throw new AssertionError("DNS not restored");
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
    }
}
"""


def replay(folder):
    for qualified, body in STUBS.items():
        package, name = qualified.rsplit(".", 1)
        (folder / (name + ".java")).write_text(f"package {package}; public class {name} {{{body}}}\n")
    (folder / "Replay.java").write_text(DRIVER)
    subprocess.run(["javac", "--release", "8", "-Xlint:-options", "-d", folder, *folder.glob("*.java"),
                    PANEL / "NetworkLink.java", PANEL / "NetworkSummary.java", PANEL / "MdnsWindow.java"], check=True)
    subprocess.run(["java", "-Djava.net.preferIPv4Stack=true", "-cp", folder, "dev.idroid.panel.Replay", folder],
                   check=True)


class NetworkLinkTest(unittest.TestCase):
    def test_handover(self):
        with tempfile.TemporaryDirectory() as tmp:
            replay(Path(tmp))


if __name__ == "__main__":
    unittest.main()
