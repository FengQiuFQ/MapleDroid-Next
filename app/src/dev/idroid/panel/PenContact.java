// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

final class PenContact {
    static final String KEY = "padPenPressure";

    // Optional IDTC extension in the finger word. Older kernels ignore slots >= 5.
    static int encode(int slot, float pressure) {
        if (!Float.isFinite(pressure)) pressure = 0;
        int tip = Math.round(65535 * Math.max(0f, Math.min(1f, pressure)));
        return 0x50000000 | (tip << 8) | slot;
    }
}
