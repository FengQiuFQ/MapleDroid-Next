// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.StandardCopyOption;
import java.util.UUID;

/** A package restart is owned by one guest boot, including after an app restart. */
final class RootlessRestart {
    private RootlessRestart() { }
    private static final String SESSION = "boot-session", REQUEST = "reboot-request", CLAIM = "reboot-claimed";

    static synchronized void newBoot(File dir) throws IOException {
        Files.createDirectories(dir.toPath());
        File temporary = File.createTempFile("boot-session.", ".new", dir);
        try {
            try (FileOutputStream out = new FileOutputStream(temporary)) {
                out.write((UUID.randomUUID().toString() + "\n").getBytes(StandardCharsets.US_ASCII));
                out.getFD().sync();
            }
            Files.move(temporary.toPath(), new File(dir, SESSION).toPath(),
                    StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            Files.deleteIfExists(new File(dir, CLAIM).toPath());
            Files.deleteIfExists(new File(dir, REQUEST).toPath());
        } finally {
            Files.deleteIfExists(temporary.toPath());
        }
    }

    private static String read(File file) throws IOException {
        if (!Files.isRegularFile(file.toPath(), LinkOption.NOFOLLOW_LINKS) || file.length() != 37) return null;
        String value = new String(Files.readAllBytes(file.toPath()), StandardCharsets.US_ASCII);
        if (!value.matches("[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\\n")) return null;
        return value;
    }

    static synchronized String claim(File dir) throws IOException {
        String session = read(new File(dir, SESSION));
        if (session == null) return null;
        if (session.equals(read(new File(dir, CLAIM)))) return session;
        File request = new File(dir, REQUEST);
        if (!session.equals(read(request))) return null;
        Files.move(request.toPath(), new File(dir, CLAIM).toPath(),
                StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        return current(dir, session) ? session : null;
    }

    static synchronized boolean current(File dir, String expected) throws IOException {
        return expected != null && expected.equals(read(new File(dir, SESSION)))
                && expected.equals(read(new File(dir, CLAIM)));
    }
}
