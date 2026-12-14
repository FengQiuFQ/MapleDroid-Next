// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.widget.Toast;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.util.Arrays;
import java.util.concurrent.atomic.AtomicBoolean;

/** User picks every file and the Android sharesheet handles peer discovery and consent. */
final class ClipShare {
    private static final int PICK = 0x4344;
    private static final AtomicBoolean busy = new AtomicBoolean();

    static void menu(Activity a) {
        new AlertDialog.Builder(a).setTitle(R.string.clip_files)
                .setItems(new String[]{a.getString(R.string.clip_out), a.getString(R.string.clip_in),
                        a.getString(R.string.clip_install)}, (d, which) -> {
                    if (which == 0) list(a);
                    else if (which == 2) Installer.installClip(a);
                    else try {
                        a.startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                                .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK);
                    } catch (android.content.ActivityNotFoundException e) { fail(a); }
                }).show();
    }

    private interface Work { Runnable run(File dir) throws IOException; }

    private static void submit(Activity a, Work work) {
        if (!busy.compareAndSet(false, true)) {
            Toast.makeText(a, R.string.clip_busy, Toast.LENGTH_SHORT).show();
            return;
        }
        new Thread(() -> {
            Runnable done;
            try { done = work.run(ClipDocuments.directory(Device.PHONE.home(a))); }
            catch (IOException | RuntimeException e) { done = () -> fail(a); }
            Runnable action = done;
            a.runOnUiThread(() -> {
                busy.set(false);
                if (a.isDestroyed() || a.isFinishing()) return;
                action.run();
            });
        }, "Clip document").start();
    }

    private static void list(Activity a) {
        submit(a, dir -> {
            File[] files = dir.listFiles(ClipDocuments::regular);
            if (files == null) throw new IOException();
            if (files.length == 0) return () -> Toast.makeText(a, R.string.clip_empty, Toast.LENGTH_LONG).show();
            Arrays.sort(files);
            String[] names = new String[files.length];
            for (int i = 0; i < names.length; ++i) names[i] = files[i].getName();
            return () -> new AlertDialog.Builder(a).setTitle(R.string.clip_out)
                    .setItems(names, (dialog, which) -> submit(a, current -> {
                        if (!dir.equals(current)) throw new IOException();
                        Uri uri = ClipShareProvider.snapshot(a, files[which]);
                        return () -> share(a, uri);
                    })).show();
        });
    }

    private static void share(Activity a, Uri uri) {
        Intent send = new Intent(Intent.ACTION_SEND).setType(a.getContentResolver().getType(uri))
                .putExtra(Intent.EXTRA_STREAM, uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        send.setClipData(ClipData.newRawUri("iDroid Clip", uri));
        try { a.startActivity(Intent.createChooser(send, a.getString(R.string.clip_out))); }
        catch (android.content.ActivityNotFoundException | SecurityException e) { fail(a); }
    }

    static void picked(Activity a, int request, int result, Intent data) {
        if (request != PICK || result != Activity.RESULT_OK || data == null) return;
        Uri uri = data.getData();
        if (uri == null || !"content".equals(uri.getScheme())) { fail(a); return; }
        submit(a, dir -> {
            ContentResolver resolver = a.getContentResolver();
            String name;
            try (Cursor c = resolver.query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                if (c == null || !c.moveToFirst()) throw new IOException();
                name = c.getString(0);
            }
            try (InputStream in = resolver.openInputStream(uri)) {
                ClipDocuments.receive(dir, name, in);
            }
            return () -> Toast.makeText(a, R.string.clip_received, Toast.LENGTH_SHORT).show();
        });
    }

    private static void fail(Activity a) {
        Toast.makeText(a, R.string.clip_file_failed, Toast.LENGTH_LONG).show();
    }
}
