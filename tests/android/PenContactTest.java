// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

public final class PenContactTest {
    public static void main(String[] args) {
        for (int i = 0; i < 5; i++) {
            if (PenContact.encode(i, -1) != 0x50000000 + i || PenContact.encode(i, 0) != 0x50000000 + i
                    || PenContact.encode(i, .5f) != 0x50800000 + i || PenContact.encode(i, 1.5f) != 0x50ffff00 + i
                    || PenContact.encode(i, Float.NaN) != 0x50000000 + i)
                throw new AssertionError("contact " + i);
        }
    }
}
