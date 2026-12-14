// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace idroid::trap {
// NetworkLink writes one network-v4 record per IPv4 address. The low bit is
// the original default-route flag. Bits 1..4 and the high 24 bits (ifindex)
// follow tiann/iDroid #1685. Bit 7 records affirmative PS/WWAN registration
// on the active data subscription. Its loss or recovery changes equality
// (NECP interface generation), never routing, cost or transport. A clear
// bit includes unavailable observations and legacy publishers.
// Only a matching record can describe this path.
struct NetworkRoute {
  uint32_t addr = 0, mask = 0, gateway = 0;  // network byte order
  uint32_t flags = 0;  // host byte order
  bool published = false;
  bool operator==(const NetworkRoute&) const = default;

  // Without a matching panel record (e.g. CLAT), keep using the live UDP
  // route probe for NECP. A saved record alone can never bring the path up.
  bool routed() const { return addr && (!published || (flags & 1)); }
  bool expensive() const { return (flags & 0x60) == 0x60; }  // cost known and metered
  // Keep the Wi-Fi control plane visible while cellular carries en0's data.
  // An idle 802.11 medium prevents guest DNS selection on a cellular default.
  int32_t media(bool wifi_bridge) const {
    return wifi_bridge && functional_type() != 5 ? 0x80 : 0x20;  // IFM_IEEE80211 / IFM_ETHER
  }
  uint32_t functional_type() const {  // IFRTYPE_FUNCTIONAL_* in XNU bsd/net/if.h
    if (!(flags & 4)) return 0;
    switch (flags & (2 | 8 | 16)) {
      case 2: return 3;   // Wi-Fi
      case 8: return 5;   // cellular
      case 16: return 2;  // wired
      default: return 0;  // VPN or ambiguous transport
    }
  }
};
NetworkRoute network_route();

// Zone suffix of an IPv6 nameserver in NetworkLink's network-dns file.
uint32_t dns_scope_id(const char* zone);
}  // namespace idroid::trap
