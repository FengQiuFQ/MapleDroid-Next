// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Build;

import java.io.BufferedReader;
import java.io.File;
import java.io.StringReader;
import java.nio.file.Files;
import java.util.Arrays;
import java.nio.charset.StandardCharsets;

/**
 * Watches for /private/var/idroid/safe-mode.txt written by ikernel when SpringBoard
 * falls back to safe mode after consecutive tweak-injected startup crashes, and surfaces
 * both an Android notification and an in-app AlertDialog identifying the culprit tweak .dylib.
 */
final class SafeModeNotice {
    static final String NAME = "safe-mode.txt";
    private static final String CHANNEL = "safemode";
    private static final int NOTIFICATION = 3;
    private static boolean queued;
    private static long generation;

    private SafeModeNotice() { }

    private static File file(Context c) {
        return new File(new File(Kernel.home(c), "root/private/var/idroid"), NAME);
    }

    /** Removes any notice left from a previous boot before starting a fresh system. */
    static synchronized void forget(Context c) {
        ++generation;
        queued = false;
        file(c).delete();
        NotificationManager nm = c.getApplicationContext().getSystemService(NotificationManager.class);
        if (nm != null) nm.cancel(NOTIFICATION);
    }

    /** Consumes the current notice only after a live activity displays it. */
    static synchronized void checkAndShow(Activity activity) {
        if (queued || activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        File f = file(activity);
        if (!f.isFile()) return;

        final byte[] contents;
        try {
            contents = Files.readAllBytes(f.toPath());
        } catch (java.io.IOException e) {
            return;
        }
        String culprit = "";
        boolean exact = false;
        try (BufferedReader br = new BufferedReader(
                new StringReader(new String(contents, StandardCharsets.UTF_8)))) {
            String line;
            while ((line = br.readLine()) != null) {
                if (line.startsWith("culprit=")) {
                    culprit = line.substring(8).trim();
                } else if (line.startsWith("exact=")) {
                    exact = "1".equals(line.substring(6).trim());
                }
            }
        } catch (Exception ignored) {
        }
        final Context app = activity.getApplicationContext();
        final String title = app.getString(R.string.safemode_title);
        final String message;
        if (culprit.isEmpty() || "unknown".equals(culprit)) {
            message = app.getString(R.string.safemode_body_unknown);
        } else if (exact) {
            message = app.getString(R.string.safemode_body_culprit, culprit);
        } else {
            message = app.getString(R.string.safemode_body_loaded, culprit);
        }

        // Notification denial must not prevent a later in-app delivery.
        try { postNotification(app, title, message); }
        catch (RuntimeException e) { android.util.Log.w("iDroid", "safe-mode notification failed", e); }
        final long boot = generation;
        queued = true;
        try {
            activity.runOnUiThread(() -> {
                synchronized (SafeModeNotice.class) {
                    try {
                        if (boot != generation || activity.isFinishing() || activity.isDestroyed()) return;
                        new AlertDialog.Builder(activity)
                                .setTitle(title)
                                .setMessage(message)
                                .setPositiveButton(android.R.string.ok, null)
                                .show();
                        // A later crash can replace the marker while delivery is queued.
                        if (Arrays.equals(contents, Files.readAllBytes(f.toPath()))) Files.deleteIfExists(f.toPath());
                    } catch (java.io.IOException | RuntimeException e) {
                        android.util.Log.w("iDroid", "safe-mode notice remains pending", e);
                    } finally {
                        if (boot == generation) queued = false;
                    }
                }
            });
        } catch (RuntimeException e) {
            queued = false;
            android.util.Log.w("iDroid", "safe-mode notice could not be queued", e);
        }
    }

    private static void postNotification(Context app, String title, String message) {
        if (Build.VERSION.SDK_INT >= 33
                && app.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                != PackageManager.PERMISSION_GRANTED) {
            return;
        }
        NotificationManager nm = app.getApplicationContext().getSystemService(NotificationManager.class);
        if (nm == null) return;
        nm.createNotificationChannel(new NotificationChannel(
                CHANNEL, app.getString(R.string.safemode_channel),
                NotificationManager.IMPORTANCE_HIGH));

        PendingIntent open = PendingIntent.getActivity(
                app, 2,
                new Intent(app, MainActivity.class)
                        .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP),
                PendingIntent.FLAG_IMMUTABLE);

        Notification n = new Notification.Builder(app, CHANNEL)
                .setSmallIcon(R.drawable.ic_launcher_monochrome)
                .setContentTitle(title)
                .setContentText(message)
                .setStyle(new Notification.BigTextStyle().bigText(message))
                .setAutoCancel(true)
                .setContentIntent(open)
                .build();
        nm.notify(NOTIFICATION, n);
    }
}
