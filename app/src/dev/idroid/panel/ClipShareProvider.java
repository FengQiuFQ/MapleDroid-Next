// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.webkit.MimeTypeMap;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.util.Locale;
import java.util.UUID;

/** Temporary, read-only snapshots. Never give a sharing target access to the live guest folder. */
public final class ClipShareProvider extends ContentProvider {
    private static final String AUTHORITY = "dev.idroid.panel.documents";
    private static final long TTL = 10 * 60 * 1000L;

    private static File cache(Context c) { return new File(c.getCacheDir(), "clip-out"); }

    static Uri snapshot(Context context, File source) throws IOException {
        if (!ClipDocuments.regular(source) || !source.equals(source.getCanonicalFile())) throw new IOException();
        File cache = cache(context);
        if (!cache.isDirectory() && !cache.mkdirs()) throw new IOException();
        File[] old = cache.listFiles();
        if (old != null) for (File f : old) if (expired(f)) f.delete();
        String id = UUID.randomUUID().toString();
        File file = new File(cache, id);
        try (InputStream in = Files.newInputStream(source.toPath(), LinkOption.NOFOLLOW_LINKS);
             OutputStream out = Files.newOutputStream(file.toPath(), java.nio.file.StandardOpenOption.CREATE_NEW)) {
            ClipDocuments.copy(in, out, ClipDocuments.LIMIT);
        } catch (IOException | RuntimeException e) {
            file.delete();
            throw e;
        }
        new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(file::delete, TTL);
        return new Uri.Builder().scheme("content").authority(AUTHORITY).appendPath(id)
                .appendPath(source.getName()).build();
    }

    private static boolean expired(File f) {
        long age = System.currentTimeMillis() - f.lastModified();
        return age < 0 || age >= TTL;
    }

    private File resolve(Uri uri) throws FileNotFoundException {
        if (uri.getPathSegments().size() != 2 || !ClipDocuments.valid(uri.getLastPathSegment()))
            throw new FileNotFoundException();
        String id = uri.getPathSegments().get(0);
        if (!id.matches("[0-9a-f-]{36}")) throw new FileNotFoundException();
        File file = new File(cache(getContext()), id);
        if (!file.isFile() || expired(file)) throw new FileNotFoundException();
        return file;
    }

    @Override public boolean onCreate() { return true; }

    @Override public String getType(Uri uri) {
        String name = uri.getLastPathSegment();
        if (name == null || !name.contains(".")) return "application/octet-stream";
        String ext = name.substring(name.lastIndexOf('.') + 1).toLowerCase(Locale.ROOT);
        String type = MimeTypeMap.getSingleton().getMimeTypeFromExtension(ext);
        return type == null ? "application/octet-stream" : type;
    }

    @Override public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (!"r".equals(mode)) throw new FileNotFoundException();
        return ParcelFileDescriptor.open(resolve(uri), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override public Cursor query(Uri uri, String[] projection, String selection, String[] args, String order) {
        File file;
        try { file = resolve(uri); } catch (FileNotFoundException e) { return null; }
        if (projection == null) projection = new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
        MatrixCursor result = new MatrixCursor(projection, 1);
        MatrixCursor.RowBuilder row = result.newRow();
        for (String key : projection) {
            if (OpenableColumns.DISPLAY_NAME.equals(key)) row.add(uri.getLastPathSegment());
            else if (OpenableColumns.SIZE.equals(key)) row.add(file.length());
            else row.add(null);
        }
        return result;
    }

    @Override public Uri insert(Uri uri, ContentValues values) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri uri, String where, String[] args) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri uri, ContentValues values, String where, String[] args) {
        throw new UnsupportedOperationException();
    }
}
