// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;

public final class ClipDocumentsTest {
    private interface Action { void run() throws IOException; }

    private static void reject(Action action) throws IOException {
        try { action.run(); } catch (IOException expected) { return; }
        throw new AssertionError("accepted invalid transfer");
    }

    public static void main(String[] args) throws IOException {
        Path home = Files.createTempDirectory("clip-test").toRealPath();
        Path container = home.resolve("root/private/var/mobile/Containers/Data/Application/A");
        Path docs = Files.createDirectories(container.resolve("Documents"));
        Path marker = Files.createDirectories(container.resolve("Library/Caches")).resolve("idroid-clip-in");
        Path metadata = container.resolve(".com.apple.mobile_container_manager.metadata.plist");
        Files.write(metadata, "dev.idroid.clip".getBytes(java.nio.charset.StandardCharsets.UTF_8));
        reject(() -> ClipDocuments.directory(home.toFile()));
        Files.createFile(marker);
        File dir = ClipDocuments.directory(home.toFile());
        if (!dir.equals(docs.toFile())) throw new AssertionError();
        byte[] original = {0, -1, 10, 0};
        String name = "测试 one.txt";
        ClipDocuments.receive(dir, name, new ByteArrayInputStream(original));
        for (String invalid : new String[]{name, "..", "", ".hidden", "a/b", "/a", "a\\b", "a\nb", "a\u202eb"})
            reject(() -> ClipDocuments.receive(dir, invalid, new ByteArrayInputStream(new byte[0])));
        Path good = docs.resolve(name);
        if (!ClipDocuments.regular(good.toFile()) || !Arrays.equals(original, Files.readAllBytes(good)))
            throw new AssertionError("content or overwrite");
        Path link = Files.createSymbolicLink(docs.resolve("link"), good);
        if (ClipDocuments.regular(link.toFile())) throw new AssertionError("link");
        reject(() -> ClipDocuments.receive(dir, "link", new ByteArrayInputStream(original)));
        reject(() -> ClipDocuments.copy(new ByteArrayInputStream(original), new ByteArrayOutputStream(), 3));
        reject(() -> ClipDocuments.receive(dir, "interrupted", new InputStream() {
            @Override public int read() throws IOException { throw new IOException("cancel"); }
        }));
        if (dir.list().length != 2) throw new AssertionError("partial file");
        Files.delete(link);
        Files.delete(good);
        Files.delete(docs);
        Files.createSymbolicLink(docs, home);
        reject(() -> ClipDocuments.directory(home.toFile()));
        Files.delete(docs);
        Files.delete(marker);
        Files.delete(marker.getParent());
        Files.delete(marker.getParent().getParent());
        Files.delete(metadata);
        for (Path p = container; p.startsWith(home); p = p.getParent()) Files.delete(p);
    }
}
