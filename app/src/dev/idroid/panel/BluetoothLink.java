// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.Activity;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.Build;
import android.os.Process;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import java.io.FileDescriptor;
import java.io.IOException;
import java.util.UUID;

/** The radio belongs to one phone boot, not to an Activity or a particular HCI connection. */
final class BluetoothLink extends BroadcastReceiver {
  static final int REQUEST = 4531;
  private static final String[] PERMISSIONS = {
      "android.permission.BLUETOOTH_SCAN", "android.permission.BLUETOOTH_CONNECT"};
  private static BluetoothLink current;
  private final Context context;
  private final String socketName;
  private final LocalServerSocket server;
  private LocalSocket client;
  private Radio radio;

  static boolean available(Context c) {
    return Build.VERSION.SDK_INT >= 31
        && c.getPackageManager().hasSystemFeature(PackageManager.FEATURE_BLUETOOTH_LE);
  }

  static boolean enabled(Context c) {
    return c.getSharedPreferences("guest-bluetooth", 0).getBoolean("enabled", false);
  }

  static synchronized void enable(Context c, boolean on) {
    on = on && available(c) && allowed(c);
    c.getSharedPreferences("guest-bluetooth", 0).edit().putBoolean("enabled", on).apply();
    if (!on && current != null) stop();
  }

  static synchronized void checkPermission(Context c) {
    if (enabled(c) && (!available(c) || !allowed(c))) enable(c, false);
  }

  static boolean allowed(Context c) {
    for (String p : PERMISSIONS)
      if (c.checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) return false;
    return true;
  }

  static boolean granted(Context c, int[] results) {
    if (results.length != PERMISSIONS.length) return false;
    for (int result : results) if (result != PackageManager.PERMISSION_GRANTED) return false;
    return allowed(c);
  }

  static void request(Activity activity) {
    activity.requestPermissions(PERMISSIONS.clone(), REQUEST);
  }

  // Bluetooth broadcasts may come from a privileged Bluetooth service outside the system UID.
  private static void register(Context c, BroadcastReceiver receiver, IntentFilter filter) {
    if (Build.VERSION.SDK_INT >= 33) c.registerReceiver(receiver, filter, Context.RECEIVER_EXPORTED);
    else c.registerReceiver(receiver, filter);
  }

  static BluetoothAdapter powered(Context c) {
    if (!available(c) || !allowed(c)) return null;
    try {
      BluetoothManager manager = c.getSystemService(BluetoothManager.class);
      BluetoothAdapter adapter = manager == null ? null : manager.getAdapter();
      return adapter != null && adapter.isEnabled() ? adapter : null;
    } catch (SecurityException | IllegalStateException unavailable) {
      return null;
    }
  }

  private BluetoothLink(Context app) throws IOException {
    context = app;
    socketName = "idroid.bt." + Process.myUid() + "." + UUID.randomUUID();
    server = new LocalServerSocket(socketName);
  }

  // No command-line override. Only advertise a listener that belongs to this boot.
  static synchronized void start(Context c, ProcessBuilder kernel) {
    Context app = c.getApplicationContext();
    checkPermission(app);
    if (current != null || !enabled(app) || powered(app) == null) return;
    try {
      BluetoothLink link = new BluetoothLink(app);
      current = link;
      register(app, link, new IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED));
      if (powered(app) == null) {
        stop();
        return;
      }
      new Thread(link::serve, "panel-radio").start();
      kernel.environment().put("IDROID_BT_SOCKET", link.socketName);
    } catch (IOException | SecurityException | IllegalStateException unavailable) {
      stop();
      Log.w("iDroidBLE", "Panel radio unavailable");
    }
  }

  static synchronized boolean running() {
    return current != null;
  }

  // Called on main, where Radio receives the GATT callbacks.
  static synchronized boolean connected() {
    return running() && current.radio != null && current.radio.connected();
  }

  @Override public void onReceive(Context c, Intent intent) {
    synchronized (BluetoothLink.class) {
      if (current == this && powered(context) == null) stop();
    }
  }

  private static void shutdown(FileDescriptor fd) {
    if (fd == null) return;
    try { Os.shutdown(fd, OsConstants.SHUT_RDWR); } catch (ErrnoException ignored) { }
  }

  static synchronized void stop() {
    BluetoothLink old = current;
    if (old == null) return;
    current = null;
    try { old.context.unregisterReceiver(old); } catch (IllegalArgumentException ignored) { }
    // Wake both accept() and the active read/write; close alone need not wake a blocked fd.
    shutdown(old.server.getFileDescriptor());
    try { old.server.close(); } catch (IOException ignored) { }
    if (old.radio != null) old.radio.cancel();
    if (old.client != null) shutdown(old.client.getFileDescriptor());
  }

  private void serve() {
    try {
      for (;;) {
        LocalSocket socket = server.accept();
        try (LocalSocket s = socket) {
          if (s.getPeerCredentials().getUid() != Process.myUid()) continue;
          synchronized (BluetoothLink.class) {
            if (current != this) return;
            client = s;
            if (powered(context) == null || !enabled(context)) return;
            radio = new Radio(context);
          }
          radio.run(s.getInputStream(), s.getOutputStream());
        } catch (IOException | SecurityException end) {
          // The controller can reconnect after a brief gap between inquiries.
        } finally {
          synchronized (BluetoothLink.class) {
            client = null;
            radio = null;
          }
        }
      }
    } catch (InterruptedException e) {
      Thread.currentThread().interrupt();
    } catch (IOException closed) {
      // stop() wakes accept(). Do not retry on a closed server.
    } finally {
      synchronized (BluetoothLink.class) {
        if (current == this) stop();
      }
    }
  }
}
