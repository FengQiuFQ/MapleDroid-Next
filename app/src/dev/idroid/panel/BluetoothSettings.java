// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.media.MediaRouter2;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;
import android.widget.Toast;

/** Status is sampled when the user opens the dialog. No peer names or identifiers. */
final class BluetoothSettings {
  static void show(Activity a) {
    boolean on = BluetoothLink.enabled(a) && BluetoothLink.allowed(a);
    int status;
    if (!BluetoothLink.available(a)) status = R.string.bt_unsupported;
    else if (!on) status = R.string.bt_disabled;
    else if (BluetoothLink.powered(a) == null) status = R.string.bt_off;
    else if (!BluetoothLink.running()) status = R.string.bt_next;
    else status = BluetoothLink.connected() ? R.string.bt_connected : R.string.bt_listening;
    AlertDialog.Builder dialog = new AlertDialog.Builder(a)
        .setTitle(R.string.bt_title)
        .setMessage(a.getString(status) + "\n\n" + a.getString(R.string.bt_explain))
        .setNegativeButton(android.R.string.cancel, null);
    if (Build.VERSION.SDK_INT >= 34)
      dialog.setNeutralButton(R.string.bt_output, (d, w) -> output(a));
    if (BluetoothLink.available(a)) {
      dialog.setPositiveButton(on ? R.string.bt_stop : R.string.bt_start, (d, w) -> {
        if (!on && !BluetoothLink.allowed(a)) BluetoothLink.request(a);
        else change(a, !on);
      });
    }
    dialog.show();
  }

  // Android routes the guest's media stream. This is independent of BLE opt-in.
  static void output(Activity a) {
    try {
      if (Build.VERSION.SDK_INT >= 34 && MediaRouter2.getInstance(a).showSystemOutputSwitcher()) return;
    } catch (SecurityException unavailable) {
    }
    toast(a, R.string.bt_output_unavailable);
  }

  static void result(Activity a, int[] grants) {
    if (BluetoothLink.granted(a, grants)) {
      change(a, true);
      return;
    }
    BluetoothLink.enable(a, false);
    new AlertDialog.Builder(a).setMessage(R.string.bt_denied)
        .setNegativeButton(android.R.string.cancel, null)
        .setPositiveButton(R.string.bt_permissions, (d, w) -> open(a,
            new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", a.getPackageName(), null))))
        .show();
  }

  private static void change(Activity a, boolean on) {
    BluetoothLink.enable(a, on);
    toast(a, !BluetoothLink.enabled(a) ? R.string.bt_disabled
        : BluetoothLink.powered(a) == null ? R.string.bt_off : R.string.bt_next);
  }

  private static void open(Activity a, Intent intent) {
    try {
      a.startActivity(intent);
    } catch (ActivityNotFoundException | SecurityException unavailable) {
      toast(a, R.string.bt_no_settings);
    }
  }

  private static void toast(Activity a, int text) {
    Toast.makeText(a, text, Toast.LENGTH_LONG).show();
  }
}
