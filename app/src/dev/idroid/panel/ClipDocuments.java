// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;

/** Only regular, top-level documents in the user's iDroid Clip container. */
final class ClipDocuments {
    static final long LIMIT = 64L << 20;

    static File directory(File home) throws IOException {
        File root = home.getCanonicalFile();
        File apps = new File(root, "root/private/var/mobile/Containers/Data/Application");
        if (!apps.equals(apps.getCanonicalFile())) throw new IOException();
        File[] dirs = apps.listFiles();
        File found = null;
        if (dirs != null) for (File dir : dirs) {
            File metadata = new File(dir, ".com.apple.mobile_container_manager.metadata.plist");
            if (!metadata.isFile() || metadata.length() > 65536 || !metadata.equals(metadata.getCanonicalFile()))
                continue;
            if (!new String(Files.readAllBytes(metadata.toPath()), StandardCharsets.ISO_8859_1)
                    .contains("dev.idroid.clip")) continue;
            File marker = new File(dir, "Library/Caches/idroid-clip-in");
            if (!marker.exists() || !marker.equals(marker.getCanonicalFile())) continue;
            File docs = new File(dir, "Documents");
            if (found != null || !docs.isDirectory() || !docs.equals(docs.getCanonicalFile())) throw new IOException();
            found = docs;
        }
        if (found == null) throw new IOException();
        return found;
    }

    static boolean valid(String name) {
        return name != null && !name.trim().isEmpty() && !name.startsWith(".")
                && name.getBytes(StandardCharsets.UTF_8).length <= 240
                && !name.matches("(?s).*[\\\\/\\p{Cntrl}\\p{Cf}].*");
    }

    static boolean regular(File file) {
        return valid(file.getName()) && Files.isRegularFile(file.toPath(), LinkOption.NOFOLLOW_LINKS)
                && file.length() <= LIMIT;
    }

    static void copy(InputStream input, OutputStream output, long limit) throws IOException {
        byte[] buffer = new byte[65536];
        int n;
        while ((n = input.read(buffer)) != -1) {
            if (n > limit) throw new IOException();
            output.write(buffer, 0, n);
            limit -= n;
        }
    }

    static void receive(File dir, String name, InputStream input) throws IOException {
        if (!valid(name) || input == null || !dir.equals(dir.getCanonicalFile())) throw new IOException();
        Path target = new File(dir, name).toPath();
        if (Files.exists(target, LinkOption.NOFOLLOW_LINKS)) throw new IOException();
        Path part = Files.createTempFile(dir.toPath(), ".incoming-", ".part");
        try {
            try (OutputStream out = Files.newOutputStream(part, StandardOpenOption.WRITE, LinkOption.NOFOLLOW_LINKS)) {
                copy(input, out, LIMIT);
            }
            // Publish a whole file without overwriting one created by the guest during the copy.
            if (!dir.equals(dir.getCanonicalFile())) throw new IOException();
            Files.createLink(target, part);
        } finally {
            Files.deleteIfExists(part);
        }
    }
}
