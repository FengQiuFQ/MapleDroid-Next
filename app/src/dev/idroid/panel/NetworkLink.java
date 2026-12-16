// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.RouteInfo;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.system.Os;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.IOException;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.StandardCopyOption;
import java.util.Arrays;

/** The default network's IPv4 prefixes and next hop, which an app cannot read from Linux's
 * routing tables. Keep one subscription across panel reconnections and activity recreation. */
final class NetworkLink extends ConnectivityManager.NetworkCallback {
    private static NetworkLink current;
    private static Context panelApp;
    private static MdnsWindow mdns;
    private final File file;
    private Network active;
    private LinkProperties properties;
    private int pathFlags;
    private byte[] wifiRoute;
    private byte[] cellRoute;
    private PacketRegistration registration;

    // Only the phone home publishes the registration bit. A paused or retired
    // writer may have no more callbacks after a failed withdrawal. A failed
    // recovery can use the same timer, but must recheck the active line.
    private static NetworkLink pendingWithdrawal;
    private static final Handler handler = new Handler(Looper.getMainLooper());
    private static final Runnable RETRY = NetworkLink::retryWithdrawal;

    // An active-data switch need not change the default Network or cause
    // a ServiceState event on the old SIM. Revalidate ownership only, never
    // poll the radio or replace a healthy listener. No READ_PHONE_STATE.
    private static final long LINE_CHECK_MS = 2000;
    private final Runnable checkLine = this::recheckLine;

    private void recheckLine() {
        synchronized (NetworkLink.class) {
            // A new route may have rearmed the timer while this one waited for the lock.
            if (current != this || registration == null || handler.hasCallbacks(checkLine)) return;
            refreshRegistration();
            if (registration != null) {
                registration.publish();
                handler.postDelayed(checkLine, LINE_CHECK_MS);
            }
        }
    }

    private void deferWithdrawal() {
        if (pendingWithdrawal == null) handler.postDelayed(RETRY, 5000);
        pendingWithdrawal = this;
    }

    private void cancelWithdrawal() {
        if (pendingWithdrawal == null || !pendingWithdrawal.file.equals(file)) return;
        pendingWithdrawal = null;
        handler.removeCallbacks(RETRY);
    }

    private static synchronized void retryWithdrawal() {
        NetworkLink link = pendingWithdrawal;
        if (link == null) return;
        pendingWithdrawal = null;
        if (link.cellRoute != null) {
            link.refreshRegistration();  // The active line may have changed since the failed write.
        } else if (!link.file.delete() && link.file.exists()) {
            // A failed full update invalidated the route, not just its bit.
            link.deferWithdrawal();
        }
    }

    private NetworkLink(File home) {
        file = new File(home, "network-v4");
    }

    static synchronized void panel(Context panel) {
        panelApp = panel == null ? null : panel.getApplicationContext();
        syncMdns();
        if (current != null) current.refreshRegistration();
    }

    // Only the phone uses files/ directly. Never watch across a home switch.
    private void syncRegistration() {
        // API 34 distinguishes network registration from display overrides.
        // An active WWAN data line can coexist with Wi-Fi, VPN or no IPv4.
        if (Build.VERSION.SDK_INT >= 33 && panelApp != null &&
                (cellRoute != null || Build.VERSION.SDK_INT >= 34) &&
                current == this && file.getParentFile().equals(panelApp.getFilesDir()) &&
                file.getParentFile().equals(Kernel.home(panelApp))) {
            if (registration == null) {
                registration = new PacketRegistration(panelApp, this::publishRegistration);
                handler.postDelayed(checkLine, LINE_CHECK_MS);
            }
            registration.refresh();
        } else if (registration != null) {
            handler.removeCallbacks(checkLine);
            registration.close();
            registration = null;
        }
    }

    // A replacement connection must not regain a stale positive from the
    // last socket. Rebind on the next ownership check, not on the I/O thread.
    static synchronized void lineDisconnected() {
        if (Build.VERSION.SDK_INT >= 34 && current != null && current.registration != null) {
            current.registration.close();
            current.publishRegistration();
        }
    }

    private void refreshRegistration() {
        syncRegistration();
        publishRegistration();
    }

    // NECP compares all 16 bytes. Bit 7 of the last, big-endian word
    // means affirmative PS/WWAN evidence, not internet reachability.
    private byte[] withRegistration() {
        boolean confirmed = registration != null && registration.confirmed();
        if (cellRoute == null || confirmed == ((cellRoute[15] & 0x80) != 0)) return cellRoute;
        byte[] next = cellRoute.clone();
        for (int i = 15; i < next.length; i += 16) next[i] ^= 0x80;
        return next;
    }

    private void installRoute(File tmp, byte[] staged) throws IOException {
        // Staging the route (and possibly DNS) can outlast the active line.
        // Recheck before publishing a positive, never transfer it to a new watch.
        if (cellRoute != null && registration != null && (staged[15] & 0x80) != 0) {
            registration.refresh();
            if (!registration.confirmed()) {
                for (int i = 15; i < staged.length; i += 16) staged[i] &= ~0x80;
                Files.write(tmp.toPath(), staged);
            }
        }
        Files.move(tmp.toPath(), file.toPath(), StandardCopyOption.ATOMIC_MOVE);
    }

    private void publishRegistration() {
        byte[] next = withRegistration();
        if (next == cellRoute) return;
        // Only update the last successful cellular route. No DNS or Wi-Fi writes.
        File tmp = new File(file.getParentFile(), "network-v4.tmp");
        // A withdrawal can be the last event before the listener is gone.
        // Retry once if cleanup cleared the obstacle. A persistent failure
        // must leave cellRoute at the last publication for the next refresh.
        boolean withdrawing = (next[15] & 0x80) == 0;
        for (int attempt = 0; attempt < 2; attempt++) {
            try {
                Files.write(tmp.toPath(), next);
                installRoute(tmp, next);
                cellRoute = next;
                cancelWithdrawal();
                return;
            } catch (IOException e) {
                if (tmp.delete() && withdrawing && attempt == 0) continue;
                deferWithdrawal();
                Log.w("iDroid", "Cannot refresh packet registration", e);
                return;
            }
        }
    }

    // All calls under NetworkLink.class. A new default first clears the old
    // snapshot, even when both networks have the same IPv4 address.
    private static void syncMdns() {
        if (panelApp == null || current == null || current.wifiRoute == null ||
                !current.file.getParentFile().equals(Kernel.home(panelApp))) {
            if (mdns != null) mdns.close();
            mdns = null;
        } else if (mdns == null || mdns.isClosed()) {
            mdns = MdnsWindow.watch(panelApp, current.file.getParentFile());
        }
    }

    static synchronized void start(Context context, File home) {
        ConnectivityManager cm = context.getApplicationContext().getSystemService(ConnectivityManager.class);
        if (cm == null || (current != null && current.file.getParentFile().equals(home))) return;
        NetworkLink next = new NetworkLink(home);
        try {
            if (current != null) {
                cm.unregisterNetworkCallback(current);
                NetworkLink previous = current;
                current = null;
                previous.refreshRegistration();
            }
            syncMdns();
            // Register first so a switch during boot is delivered after this snapshot.
            cm.registerDefaultNetworkCallback(next);
            current = next;
            next.active = cm.getActiveNetwork();
            if (next.active != null) {
                next.pathFlags = flags(cm.getNetworkCapabilities(next.active));
                next.properties = cm.getLinkProperties(next.active);
            }
        } catch (RuntimeException e) {
            // A registered callback can still supply a missing initial snapshot.
            Log.w("iDroid", "Default network unavailable", e);
        }
        next.write();
    }

    // Only onAvailable selects a new default. Drop both halves of the old
    // snapshot even if the new network reuses its IPv4 address.
    private void select(Network network) {
        active = network;
        properties = null;
        pathFlags = 0;
        write();
    }

    @Override public void onAvailable(Network network) {
        synchronized (NetworkLink.class) {
            if (current == this && !network.equals(active)) select(network);
        }
    }

    @Override public void onCapabilitiesChanged(Network network, NetworkCapabilities caps) {
        synchronized (NetworkLink.class) {
            if (current != this || !network.equals(active)) return;
            int updated = flags(caps);
            if (pathFlags == updated) {
                refreshRegistration();  // a data SIM change can preserve all flags
                return;
            }
            pathFlags = updated;
            if (properties != null) write();
        }
    }

    @Override public void onLinkPropertiesChanged(Network network, LinkProperties links) {
        synchronized (NetworkLink.class) {
            if (current != this || !network.equals(active)) return;
            properties = links;
            write();
        }
    }

    @Override public void onLost(Network network) {
        synchronized (NetworkLink.class) {
            if (current == this && network.equals(active)) select(null);
        }
    }

    // network-v4 uses the transport bits and host index from tiann/iDroid #1685.
    // Cost is independent of transport, including on VPNs and metered Wi-Fi.
    private static int flags(NetworkCapabilities caps) {
        if (caps == null) return 0;
        int value = 4 | 32;  // transport known, cost known
        boolean unmetered = caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED)
                || (Build.VERSION.SDK_INT >= 30 &&
                    caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_TEMPORARILY_NOT_METERED));
        if (!unmetered) value |= 64;
        if (caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN)
                && !caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) {
            if (caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) value |= 2;
            if (caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) value |= 8;
            if (caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) value |= 16;
        }
        return value;
    }

    private static int indexBits(String name) {
        if (name == null) return 0;
        try {
            int index = Os.if_nametoindex(name);
            return index > 0 && index <= 0xffffff ? index << 8 : 0;
        } catch (SecurityException hidden) {
            return 0;  // The route remains usable when Android hides the interface.
        }
    }

    // One 16-byte record per IPv4 address. A direct default has no gateway.
    private void write() {
        File tmp = new File(file.getParentFile(), "network-v4.tmp");
        boolean registered = cellRoute != null && (cellRoute[15] & 0x80) != 0;
        boolean wifi = false;
        boolean cellular = false;
        try {
            ByteArrayOutputStream routes = new ByteArrayOutputStream();
            try (DataOutputStream out = new DataOutputStream(routes)) {
                if (properties != null) {
                    byte[] gateway = new byte[4];
                    int flags = pathFlags | indexBits(properties.getInterfaceName());
                    for (RouteInfo r : properties.getRoutes()) {
                        if (r.isDefaultRoute() && r.getDestination().getAddress() instanceof Inet4Address) {
                            flags |= 1;  // original default-route bit
                            if (r.getGateway() instanceof Inet4Address) gateway = r.getGateway().getAddress();
                            break;
                        }
                    }
                    for (LinkAddress a : properties.getLinkAddresses()) {
                        if (!(a.getAddress() instanceof Inet4Address)) continue;
                        // A known default with a single transport (not VPN or mixed).
                        if ((flags & 31) == 7) wifi = true;
                        if ((flags & 31) == 13) cellular = true;
                        out.write(a.getAddress().getAddress());
                        int prefix = a.getPrefixLength();
                        out.writeInt(prefix == 0 ? 0 : -1 << (32 - prefix));
                        out.write(gateway);
                        out.writeInt(flags);
                    }
                }
            }
            byte[] records = routes.toByteArray();
            cellRoute = cellular ? records : null;
            syncRegistration();
            if (cellular) {
                cellRoute = withRegistration();
                records = cellRoute;
            }
            Files.write(tmp.toPath(), records);
            // Install DNS and arm the observer before the route rename wakes the guest.
            writeDns(properties);
            byte[] next = wifi ? records : null;
            // The same Network can change its IPv4 addresses or interface index.
            if (mdns != null && !Arrays.equals(wifiRoute, next)) {
                mdns.close();
                mdns = null;
            }
            wifiRoute = next;
            syncMdns();
            installRoute(tmp, records);
            cancelWithdrawal();
            WifiLink.refresh();
        } catch (IOException e) {
            cellRoute = null;
            syncRegistration();
            wifiRoute = null;
            syncMdns();
            tmp.delete();
            if (file.delete() || !file.exists()) cancelWithdrawal();
            else if (registered || (pendingWithdrawal != null && pendingWithdrawal.file.equals(file)))
                deferWithdrawal();
            // No routes were published, so no DNS servers of this network either:
            // clear the previous network's list rather than leave it stale.
            writeDns(null);
            Log.w("iDroid", "Cannot update network-v4", e);
        }
    }

    // The default network's DNS servers, one per line, for the kernel's UDP resolver
    // fallback on devices where Android's dnsproxyd socket is not connectable from an
    // app UID (and there is no /etc/resolv.conf to fall back on).
    //
    // Publish an empty list on a network with strict or active opportunistic
    // Private DNS so the guest cannot use a plaintext fallback there.
    private void writeDns(LinkProperties properties) {
        File dns = new File(file.getParentFile(), "network-dns");
        File tmp = new File(file.getParentFile(), "network-dns.tmp");
        StringBuilder servers = new StringBuilder();
        if (properties != null && !privateDnsActive(properties))
            for (InetAddress a : properties.getDnsServers()) {
                String host = a.getHostAddress();
                if (host != null) servers.append(host).append('\n');
            }
        byte[] next = servers.toString().getBytes(StandardCharsets.UTF_8);
        // A duplicate callback need not risk losing a valid list to a failed
        // rewrite. Compare the file itself: missing is not an empty policy.
        try {
            if (Files.isRegularFile(dns.toPath(), LinkOption.NOFOLLOW_LINKS) && dns.length() == next.length
                    && Arrays.equals(next, Files.readAllBytes(dns.toPath()))) return;
        } catch (IOException ignored) {
            // An unreadable publication still needs replacing.
        }
        for (int attempt = 0; attempt < 2; attempt++) {
            try {
                Files.write(tmp.toPath(), next);
                Files.move(tmp.toPath(), dns.toPath(), StandardCopyOption.ATOMIC_MOVE);
                return;
            } catch (IOException e) {
                // Withdraw the old servers before retrying: the new policy
                // may forbid plaintext DNS even if publication is interrupted.
                dns.delete();
                if (tmp.delete() && attempt == 0) continue;
                Log.w("iDroid", "Cannot update network-dns", e);
                return;
            }
        }
    }

    private static boolean privateDnsActive(LinkProperties properties) {
        return Build.VERSION.SDK_INT >= 28
                && (properties.getPrivateDnsServerName() != null || properties.isPrivateDnsActive());
    }
}
