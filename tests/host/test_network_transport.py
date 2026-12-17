# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay the production multi-network publisher with synthetic Android services."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from test_network_dns import PANEL, STUBS as DNS_STUBS

STUBS = dict(DNS_STUBS)
STUBS.update({
    "android.content.Context": """
        public android.net.ConnectivityManager cm = new android.net.ConnectivityManager();
        public Context getApplicationContext() { return this; }
        public <T> T getSystemService(Class<T> type) { return type.cast(cm); }
    """,
    "android.net.NetworkCapabilities": """
        public static final int TRANSPORT_WIFI=1, TRANSPORT_CELLULAR=0, TRANSPORT_ETHERNET=3, TRANSPORT_VPN=4;
        public static final int NET_CAPABILITY_NOT_VPN=15, NET_CAPABILITY_NOT_METERED=11,
                                NET_CAPABILITY_TEMPORARILY_NOT_METERED=25;
        public int transports;
        public boolean metered, temporary, vpn;
        public NetworkCapabilities(int bits) { transports=bits; }
        public boolean hasTransport(int t) { return (transports & (1<<t)) != 0; }
        public boolean hasCapability(int c) {
            return c==NET_CAPABILITY_NOT_VPN ? !vpn :
                   c==NET_CAPABILITY_NOT_METERED ? !metered : temporary;
        }
    """,
    "android.net.ConnectivityManager": """
        public static class NetworkCallback {
            public void onAvailable(Network n) {}
            public void onLost(Network n) {}
            public void onLinkPropertiesChanged(Network n, LinkProperties p) {}
            public void onCapabilitiesChanged(Network n, NetworkCapabilities c) {}
        }
        public Network active;
        public boolean deny;
        public int capabilityQueries;
        public NetworkCallback primary, vpn;
        public java.util.Map<Network,LinkProperties> links = new java.util.HashMap<>();
        public java.util.Map<Network,NetworkCapabilities> caps = new java.util.HashMap<>();
        public Network getActiveNetwork() { return active; }
        public Network[] getAllNetworks() { return new Network[0]; }
        public LinkProperties getLinkProperties(Network n) { return links.get(n); }
        public NetworkCapabilities getNetworkCapabilities(Network n) {
            capabilityQueries++;
            if (deny) throw new SecurityException();
            return caps.get(n);
        }
        public void registerDefaultNetworkCallback(NetworkCallback c) { primary=c; }
        public void registerNetworkCallback(NetworkRequest r, NetworkCallback c) { vpn=c; }
        public void unregisterNetworkCallback(NetworkCallback c) {}
    """,
    "android.net.LinkAddress": """
        public java.net.InetAddress address;
        public java.net.InetAddress getAddress() { return address; }
        public int getPrefixLength() { return 24; }
    """,
    "android.net.IpPrefix": """
        private String address="0.0.0.0";
        private int prefix;
        public IpPrefix() {}
        public IpPrefix(String address, int prefix) { this.address=address; this.prefix=prefix; }
        public java.net.InetAddress getAddress() {
            try { return java.net.InetAddress.getByName(address); }
            catch (Exception e) { throw new AssertionError(e); }
        }
        public int getPrefixLength() { return prefix; }
    """,
    "android.net.RouteInfo": """
        public static final int RTN_UNICAST=1;
        public int getType() { return RTN_UNICAST; }
        private IpPrefix prefix=new IpPrefix();
        public RouteInfo() {}
        public RouteInfo(String address, int bits) { prefix=new IpPrefix(address,bits); }
        public boolean isDefaultRoute() { return prefix.getPrefixLength()==0; }
        public IpPrefix getDestination() { return prefix; }
        public java.net.InetAddress getGateway() { return null; }
    """,
    "android.system.Os": """
        public static int if_nametoindex(String name) {
            if (name.equals("hidden")) throw new SecurityException();
            return Integer.parseInt(name);
        }
    """,
    "dev.idroid.panel.WifiLink": "static void refresh() {}",
})
STUBS["android.net.LinkProperties"] = STUBS["android.net.LinkProperties"].replace(
    "public java.util.List<LinkAddress> getLinkAddresses() { return java.util.Collections.emptyList(); }",
    "public String iface=\"7\"; public LinkAddress address = new LinkAddress(); "
    "public java.util.List<LinkAddress> getLinkAddresses() { return java.util.Collections.singletonList(address); }")
STUBS["android.net.LinkProperties"] = STUBS["android.net.LinkProperties"].replace(
    "public java.util.List<RouteInfo> getRoutes() { return java.util.Collections.emptyList(); }",
    "public java.util.List<RouteInfo> routes=new java.util.ArrayList<>(java.util.Collections.singletonList(new RouteInfo())); "
    "public java.util.List<RouteInfo> getRoutes() { return routes; }")
STUBS["android.net.LinkProperties"] = STUBS["android.net.LinkProperties"].replace(
    "public String getInterfaceName() { return null; }", "public String getInterfaceName() { return iface; }")

DRIVER = r"""package dev.idroid.panel;
import android.content.Context;
import android.net.*;
import java.nio.*;
import java.nio.file.*;
import java.net.InetAddress;
import java.util.Collections;
public class TransportReplay {
    static Path home;
    static int count;
    static void expect(int... flags) throws Exception {
        byte[] bytes=Files.readAllBytes(home.resolve("network-v4"));
        if (bytes.length!=flags.length*16) throw new AssertionError("record count");
        ByteBuffer b=ByteBuffer.wrap(bytes);
        for (int i=0;i<flags.length;i++)
            if (b.getInt(i*16+12)!=flags[i]) throw new AssertionError("flags "+Integer.toHexString(b.getInt(i*16+12)));
        count++;
    }
    static LinkProperties link(String index,String ip,String dns) throws Exception {
        LinkProperties p=new LinkProperties(); p.iface=index;
        p.address.address=InetAddress.getByName(ip);
        p.setDnsServers(Collections.singletonList(InetAddress.getByName(dns))); return p;
    }
    public static void main(String[] args) throws Exception {
        home=Paths.get(args[0]); Context c=new Context(); ConnectivityManager cm=c.cm;
        Network a=new Network(); cm.active=a;
        LinkProperties p=link("7","192.0.2.1","192.0.2.53"); cm.links.put(a,p);
        NetworkCapabilities wifi=new NetworkCapabilities(1<<1); cm.caps.put(a,wifi);
        NetworkLink.start(c,home.toFile()); expect(0x0727);
        NetworkCapabilities cell=new NetworkCapabilities(1); cell.metered=true; cm.caps.put(a,cell);
        cm.caps.put(a,wifi); // Deliberately stale synchronous service reply.
        cm.primary.onCapabilitiesChanged(a,cell); expect(0x076d);
        cell.temporary=true; cm.primary.onCapabilitiesChanged(a,cell); expect(0x072d);
        cm.caps.put(a,wifi); wifi.metered=true; cm.primary.onCapabilitiesChanged(a,wifi); expect(0x0767);
        wifi.metered=false; cm.primary.onCapabilitiesChanged(a,wifi); expect(0x0727);
        cm.caps.put(a,null); cm.primary.onCapabilitiesChanged(a,null); expect(0x0701);
        cm.caps.put(a,wifi); cm.primary.onCapabilitiesChanged(a,wifi);
        p.iface="hidden"; cm.primary.onLinkPropertiesChanged(a,p); expect(0x27);
        p.iface="7"; cm.primary.onLinkPropertiesChanged(a,p); expect(0x0727);
        Network v=new Network(); LinkProperties vp=link("8","198.51.100.1","198.51.100.53");
        cm.links.put(v,vp); NetworkCapabilities vpn=new NetworkCapabilities(1<<4); vpn.vpn=true;
        // An unsorted full VPN default need not use /0 or the conventional /1 pair.
        vp.routes=java.util.Arrays.asList(new RouteInfo("192.0.0.0",2),new RouteInfo("0.0.0.0",2),
                new RouteInfo("128.0.0.0",2),new RouteInfo("64.0.0.0",2));
        cm.caps.put(v,vpn); cm.vpn.onAvailable(v); expect(0x0825,0x0727);
        vp.routes=vp.routes.subList(0,3); cm.vpn.onLinkPropertiesChanged(v,vp); expect(0x0727);
        vp.routes=java.util.Arrays.asList(new RouteInfo("128.0.0.0",1),new RouteInfo("0.0.0.0",2),
                new RouteInfo("64.0.0.0",2),new RouteInfo("0.0.0.0",3));
        cm.vpn.onLinkPropertiesChanged(v,vp); expect(0x0825,0x0727);
        if (!new String(Files.readAllBytes(home.resolve("network-dns")),"UTF-8").equals("198.51.100.53\n"))
            throw new AssertionError("VPN DNS precedence");
        vpn.metered=true; cm.vpn.onCapabilitiesChanged(v,vpn); expect(0x0865,0x0727);
        // Android may select a VPN with intentional reserved-space exclusions.
        // It is still published as defaultNetwork even without complete /0 coverage.
        vp.routes=java.util.Arrays.asList(new RouteInfo("0.0.0.0",1),new RouteInfo("128.0.0.0",2),
                new RouteInfo("192.0.0.0",3));
        cm.active=v; cm.primary.onAvailable(v); expect(0x0864);
        cm.active=a; cm.primary.onAvailable(a); expect(0x0727);
        cm.vpn.onLost(v); expect(0x0727);
        // Leave genuinely different callback capabilities cached for a before
        // selecting another default. Reselecting a must query its new Wi-Fi value.
        cell.temporary=false; cm.primary.onCapabilitiesChanged(a,cell); expect(0x076d);
        Network next=new Network(); cm.active=next;
        cm.links.put(next,link("9","192.0.2.1","192.0.2.53")); cm.caps.put(next,wifi);
        cm.primary.onAvailable(next); expect(0x0927);
        cm.caps.put(a,cell); cm.primary.onCapabilitiesChanged(a,cell); expect(0x0927);
        Network denied=new Network(); cm.active=denied;
        cm.links.put(denied,link("10","192.0.2.1","192.0.2.53"));
        int queries=cm.capabilityQueries;
        cm.deny=true; cm.primary.onAvailable(denied); expect(0x0a01);
        if (cm.capabilityQueries!=queries+1) throw new AssertionError("denial did not reach service");
        cm.deny=false; cm.primary.onCapabilitiesChanged(denied,wifi); expect(0x0a27);
        cm.active=a; cm.caps.put(a,wifi); queries=cm.capabilityQueries;
        cm.primary.onAvailable(a); expect(0x0727);
        if (cm.capabilityQueries!=queries+1) throw new AssertionError("reselection kept stale cache");
        System.out.println("transport replay: "+count+" file-backed cases ok");
    }
}
"""
ROUTE_INTERFACE_DRIVER = r"""// Synthetic route records; exercise the real production NET_RT_DUMP serializer.
#include <cstdio>
#include <cstring>
#include <sys/socket.h>
#include "kernel/network_route.h"
#include "kernel/proc.h"
#include "kernel/trap.h"
namespace idroid::wifi {
bool enabled() { return false; }
bool powered() { return false; }
bool associated() { return false; }
}
namespace idroid::proc { int32_t self_pid() { return 1; } Transfers& transfers() { static Transfers value{}; return value; } }
namespace idroid::path { const char* root() { return "/"; } size_t root_len() { return 1; } }
namespace idroid::trap {
static NetworkRoute fixture;
NetworkRoute network_route() { return fixture; }
uint32_t net_guest_ifindex_to_host(uint32_t) { return 0; }
uint32_t net_host_ifindex_to_guest(uint32_t) { return 0; }
bool net_loopback(const sockaddr_storage&) { return false; }
bool copy_in(void* dst, uint64_t src, size_t n) { memcpy(dst, reinterpret_cast<void*>(src), n); return true; }
bool copy_out(uint64_t dst, const void* src, size_t n) { memcpy(reinterpret_cast<void*>(dst), src, n); return true; }
Sys net_mib(const int*, unsigned, uint64_t, uint64_t);
}
int main() {
  using namespace idroid::trap;
  fixture.addr = 1; fixture.mask = 0xffffff; fixture.published = true; fixture.flags = 0x0864;
  const int name[] = {4,17,0,2,1,0};
  unsigned char bytes[256] = {};
  auto dump = [&] {
    uint64_t size = sizeof bytes;
    auto result = net_mib(name, 6, reinterpret_cast<uint64_t>(bytes), reinterpret_cast<uint64_t>(&size));
    return result.err ? UINT64_MAX : size;
  };
  if (!fixture.routed() || dump() != 0) {
    fprintf(stderr, "NET_RT_DUMP published nondefault omitted: FAILED\n"); return 1;
  }
  fixture.flags |= 1;
  if (!fixture.routed() || dump() != 144 || bytes[2] != 5 || bytes[3] != 4) return 2;
  fixture.addr = 0;
  if (fixture.routed() || dump() != 0) return 3;
  puts("route interface replay: 3 cases ok");
}
"""

class NetworkTransportTest(unittest.TestCase):
    def test_same_address_capabilities_and_multi_network_records(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder=Path(tmp)
            for qualified,body in STUBS.items():
                package,name=qualified.rsplit(".",1)
                (folder/(name+".java")).write_text(f"package {package}; public class {name} {{{body}}}\n")
            (folder/'TransportReplay.java').write_text(DRIVER)
            subprocess.run(['javac','--release','8','-d',str(folder),*map(str,folder.glob('*.java')),
                            str(PANEL/'NetworkLink.java')],check=True)
            subprocess.run(['java','-cp',str(folder),'dev.idroid.panel.TransportReplay',str(folder)],check=True)
    def test_published_default_bit_is_independent_of_effective_reachability(self):
        root = Path(__file__).resolve().parents[2]
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            source = folder / 'route-interface.cpp'
            source.write_text(ROUTE_INTERFACE_DRIVER)
            binary = folder / 'route-interface'
            subprocess.run(['c++', '-std=gnu++20', '-O2', '-pthread', '-I', str(root),
                            str(source), str(root / 'kernel/bsd_if.cpp'),
                            str(root / 'kernel/darwin.cpp'), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

"""No real network service, application permissions or physical route is exercised."""
