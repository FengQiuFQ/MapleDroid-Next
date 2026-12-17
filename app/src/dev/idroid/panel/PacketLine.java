// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.Context;
import android.provider.Settings;
import android.telephony.SubscriptionManager;

/** Keep the subscription ID local. A temporary active line is not necessarily
 * the user's default data line, even if connectivity never changes. */
final class PacketLine {
    private PacketLine() {}

    static int current(Context app) {
        if (Settings.Global.getInt(app.getContentResolver(), Settings.Global.AIRPLANE_MODE_ON, -1) != 0)
            return SubscriptionManager.INVALID_SUBSCRIPTION_ID;
        return SubscriptionManager.getActiveDataSubscriptionId();
    }
}
