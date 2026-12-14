// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.util.Arrays;
import java.util.Random;

public final class BluetoothReportsTest {
  private static final String MAC = "02:05:04:03:02:01";

  private static void check(boolean ok) {
    if (!ok)
      throw new AssertionError();
  }

  public static void main(String[] args) {
    BluetoothReports.Advertisements duplicates = new BluetoothReports.Advertisements();
    byte[] flags = {2, 1, 6};
    check(duplicates.accept(MAC, flags, false, 0));
    check(!duplicates.accept(MAC, flags.clone(), false, 100));
    check(duplicates.accept(MAC, flags, true, 110));
    byte[] withHid = {2, 1, 6, 3, 3, 18, 24};
    check(duplicates.accept(MAC, withHid, true, 120));
    check(!duplicates.accept(MAC, withHid, true, 919));
    check(duplicates.accept(MAC, withHid, true, 920));
    duplicates.clear();
    check(duplicates.accept(MAC, withHid, true, 921));
    byte[] raw = new byte[40];
    raw[0] = 33;
    raw[1] = -1;
    raw[34] = 3;
    raw[35] = 3;
    raw[36] = 18;
    raw[37] = 24;
    byte[] hid = BluetoothReports.le(MAC, true, true, -42, raw)[0];
    check(hid[6] == 1 && hid[5] == 0 && hid[13] == 4 && hid[18] == -42);
    check(Arrays.equals(Arrays.copyOfRange(hid, 14, 18), Arrays.copyOfRange(raw, 34, 38)));
    raw[0] = 30;
    raw[31] = 6;
    raw[32] = 9;
    byte[][] parts = BluetoothReports.le(MAC, false, true, -42, raw);
    check(parts[0][13] == 31 && parts[1][5] == 4 && parts[1][13] == 7);
    Random random = new Random(42);
    for (int i = 0; i < 10000; i++) {
      byte[] input = new byte[random.nextInt(512)];
      random.nextBytes(input);
      for (byte[] p : BluetoothReports.le(MAC, false, false, -50, input)) {
        if (p == null)
          continue;
        check(p.length == p[2] + 3 && p.length == 15 + p[13] && p[13] <= 31);
        int pos = 14;
        while (pos < p.length - 1) pos += 1 + (p[pos] & 255);
        check(pos == p.length - 1);
      }
    }
    System.out.println("BluetoothReportsTest passed, including 10000 randomized advertisements");
  }
}
