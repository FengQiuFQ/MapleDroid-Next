// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.util.Arrays;
import java.util.LinkedHashMap;

// Bluetooth Core Vol 4 Part E, LE Advertising Report.
final class BluetoothReports {
  private BluetoothReports() {}

  // Different payloads from the same peer (notably a name or service that
  // arrives in a scan response) must survive duplicate suppression.
  static final class Advertisements {
    private static final class Entry {
      long time;
      byte[] data;
      boolean connectable;
    }
    private final LinkedHashMap<String, Entry> last = new LinkedHashMap<>();

    boolean accept(String mac, byte[] raw, boolean connectable, long now) {
      Entry entry = last.get(mac);
      if (entry != null && now - entry.time < 800 && entry.connectable == connectable
          && Arrays.equals(entry.data, raw))
        return false;
      if (entry == null) {
        if (last.size() >= 512)
          last.remove(last.keySet().iterator().next());
        entry = new Entry();
        last.put(mac, entry);
      }
      entry.time = now;
      entry.connectable = connectable;
      entry.data = raw.clone();
      return true;
    }

    void clear() {
      last.clear();
    }
  }

  private static void address(byte[] packet, int offset, String mac) {
    for (int i = 0; i < 6; i++)
      packet[offset + 5 - i] = (byte) Integer.parseInt(mac.substring(i * 3, i * 3 + 2), 16);
  }

  // Android may concatenate advertising data and the scan response. Never
  // split a field, truncate a UUID or pass malformed lengths to bluetoothd.
  static byte[][] le(String mac, boolean random, boolean connectable, int rssi, byte[] raw) {
    byte[][] result = new byte[2][];
    byte[] data = new byte[31];
    int used = 0, part = 0;
    for (int pos = 0; pos < raw.length;) {
      int size = 1 + (raw[pos] & 255);
      if (size == 1 || size > raw.length - pos)
        break;
      if (size <= 31) {
        if (used + size > 31) {
          result[part] = report(mac, random, connectable, rssi, part, data, used);
          if (++part == 2)
            return result;
          used = 0;
        }
        System.arraycopy(raw, pos, data, used, size);
        used += size;
      }
      pos += size;
    }
    if (used > 0)
      result[part] = report(mac, random, connectable, rssi, part, data, used);
    return result;
  }

  private static byte[] report(
      String mac, boolean random, boolean connectable, int rssi, int part, byte[] data, int len) {
    byte[] p = new byte[15 + len];
    p[0] = 4;
    p[1] = 0x3e;
    p[2] = (byte) (12 + len);
    p[3] = 2;
    p[4] = 1;
    p[5] = (byte) (part == 1 ? 4 : connectable ? 0 : 3);
    p[6] = (byte) (random ? 1 : 0);
    address(p, 7, mac);
    p[13] = (byte) len;
    System.arraycopy(data, 0, p, 14, len);
    p[14 + len] = (byte) rssi;
    return p;
  }
}
