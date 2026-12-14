// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.bluetooth.BluetoothDevice;
import android.bluetooth.le.ScanResult;
import android.content.Context;
import android.os.*;
import java.io.*;
import java.util.*;
import java.util.concurrent.*;

// H4 event formats from Bluetooth Core Vol 4 Part E, 7.7.38 and 7.7.65.2.
// Only the authenticated controller can start this session.
final class Radio implements BluetoothScan.Listener {
  private final Context context;
  private final Handler main = new Handler(Looper.getMainLooper());
  private final BluetoothScan scan = new BluetoothScan();
  private final BlockingQueue<byte[]> events = new ArrayBlockingQueue<>(256);
  private final BluetoothReports.Advertisements last = new BluetoothReports.Advertisements();
  private final Map<String, BluetoothDevice> devices = new LinkedHashMap<>();
  private final GattLink link = new GattLink(events);
  private boolean running;
  private volatile boolean closed;

  Radio(Context context) {
    this.context = context;
  }

  boolean connected() { return !closed && link.connected(); }

  // Do not begin a queued operation after the user has stopped the bridge.
  void cancel() { closed = true; }

  private void command(Runnable action) {
    main.post(() -> {
      if (closed) return;
      BluetoothLink.checkPermission(context);
      if (!closed) action.run();
    });
  }

  void run(InputStream in, OutputStream out) throws IOException, InterruptedException {
    Thread writer = new Thread(() -> {
      try {
        while (!Thread.interrupted()) out.write(events.take());
      } catch (InterruptedException | IOException end) {
        try {
          in.close();
        } catch (IOException ignored) {
        }
      }
    }, "radio-events");
    writer.start();
    try {
      int state;
      while (!closed && (state = in.read()) >= 0) {
        if (state == 4) {
          byte[] peer = new byte[7];
          new DataInputStream(in).readFully(peer);
          command(() -> {
            StringBuilder key = new StringBuilder();
            for (int i = 6; i > 0; i--) {
              if (i != 6)
                key.append(':');
              key.append(String.format(Locale.ROOT, "%02X", peer[i] & 255));
            }
            link.connect(context, devices.get(key.toString()), peer);
          });
          continue;
        }
        if (state == 5) {
          command(() -> link.close(true));
          continue;
        }
        if (state == 6) {
          int n = in.read();
          if (n < 1)
            break;
          byte[] att = new byte[n];
          new DataInputStream(in).readFully(att);
          command(() -> link.request(att));
          continue;
        }
        if (state > 1)
          break;
        final int request = state;
        command(() -> update(request));
      }
    } finally {
      cancel();
      writer.interrupt();
      main.post(() -> {
        update(0);
        link.close(false);
      });
    }
  }

  private void update(int state) {
    boolean le = state == 1;
    if (le == running) return;
    running = le;
    if (le) {
      scan.start(context, this);
    } else {
      scan.close();
      last.clear();
    }
  }

  @Override
  public void failed(int code) {
    // A failed registration is no longer active. Wait for an explicit guest enable.
    update(0);
    if (!closed) BluetoothLink.checkPermission(context);
    android.util.Log.w("iDroidBLE", "Radio scan failed " + code);
  }

  @Override
  public void report(ScanResult r) {
    if (closed || !running) return;
    if (!BluetoothLink.allowed(context)) {
      BluetoothLink.checkPermission(context);
      return;
    }
    String mac;
    try {
      mac = r.getDevice().getAddress();
    } catch (SecurityException denied) {
      BluetoothLink.checkPermission(context);
      return;
    }
    if (r.isConnectable()) {
      devices.remove(mac);
      if (devices.size() >= 512)
        devices.remove(devices.keySet().iterator().next());
      devices.put(mac, r.getDevice());
    }
    long now = SystemClock.elapsedRealtime();
    // Leave space for connection and ATT responses during a burst of reports.
    if (events.remainingCapacity() < 32)
      return;
    byte[] raw = r.getScanRecord().getBytes();
    if (!last.accept(mac, raw, r.isConnectable(), now))
      return;
    try {
      boolean random = Build.VERSION.SDK_INT >= 35 && r.getDevice().getAddressType() == 1;
      for (byte[] p : BluetoothReports.le(mac, random, r.isConnectable(), r.getRssi(), raw))
        if (p != null)
          events.offer(p);
    } catch (SecurityException denied) {
      BluetoothLink.checkPermission(context);
    }
  }
}
