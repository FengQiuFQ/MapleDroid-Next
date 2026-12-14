// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.hardware.input.InputManager;
import android.os.Build;
import android.view.InputDevice;
import android.view.KeyEvent;
import java.util.BitSet;

/** Forward held keys from an external keyboard to the focused phone or tablet. */
final class GuestKeyboard implements InputManager.InputDeviceListener {
    private final BitSet held = new BitSet();
    private int deviceId = -1;
    private PanelLink target;

    boolean handle(KeyEvent e, PanelLink link) {
        if (link == null || Build.VERSION.SDK_INT < 29 || !e.isFromSource(InputDevice.SOURCE_KEYBOARD))
            return false;
        InputDevice d = e.getDevice();
        if (d == null || d.isVirtual() || !d.isExternal()
                || d.getKeyboardType() != InputDevice.KEYBOARD_TYPE_ALPHABETIC) return false;
        int usage = MacKeyMap.androidKeyCodeToHid(e.getKeyCode());
        if (usage == 0) return false;

        if (e.getAction() == KeyEvent.ACTION_DOWN) {
            if (e.getRepeatCount() > 0) return deviceId == e.getDeviceId() && held.get(usage);
            if (deviceId != e.getDeviceId() || target != link) release();
            deviceId = e.getDeviceId();
            target = link;
            if (!held.get(usage)) link.hidKey(PanelLink.PAGE_KEYBOARD, usage, true);
            held.set(usage);
            return true;
        }
        if (e.getAction() != KeyEvent.ACTION_UP || deviceId != e.getDeviceId() || !held.get(usage))
            return false;
        held.clear(usage);
        target.hidKey(PanelLink.PAGE_KEYBOARD, usage, false);
        return true;
    }

    void release() {
        for (int key = held.nextSetBit(0); key >= 0; key = held.nextSetBit(key + 1))
            target.hidKey(PanelLink.PAGE_KEYBOARD, key, false);
        held.clear();
        deviceId = -1;
        target = null;
    }

    @Override public void onInputDeviceRemoved(int id) { if (deviceId == id) release(); }
    @Override public void onInputDeviceChanged(int id) {}
    @Override public void onInputDeviceAdded(int id) {}
}
