// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InterruptedIOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;

public final class SileoRefreshReviewTest {
    private SileoRefreshReviewTest() { }
    private static void check(boolean ok, String message) {
        if (!ok) throw new AssertionError(message);
    }
    private static void octal(byte[] h, int offset, int len, int n) {
        byte[] s = String.format("%0" + (len - 1) + "o", n).getBytes(StandardCharsets.US_ASCII);
        System.arraycopy(s, 0, h, offset, s.length);
    }
    private static void entry(OutputStream out, String name, int mode, boolean dir) throws IOException {
        byte[] h = new byte[512];
        byte[] s = name.getBytes(StandardCharsets.US_ASCII);
        System.arraycopy(s, 0, h, 0, s.length);
        octal(h, 100, 8, mode);
        octal(h, 124, 12, 0);
        Arrays.fill(h, 148, 156, (byte) ' ');
        h[156] = (byte) (dir ? '5' : '0');
        int sum = 0;
        for (byte b : h) sum += b & 255;
        octal(h, 148, 8, sum);
        out.write(h);
    }
    private static List<SileoDownload.Item> items(byte[] bytes) throws Exception {
        StringBuilder hex = new StringBuilder();
        for (byte b : MessageDigest.getInstance("SHA-256").digest(bytes)) hex.append(String.format("%02x", b & 255));
        return Collections.singletonList(new SileoDownload.Item("fixture", bytes.length, hex.toString(), "https://fixture.invalid/input"));
    }
    private static void staging(Path tmp) throws Exception {
        Path root = tmp.resolve("root"), jb = root.resolve("private/var/jb");
        Files.createDirectories(jb.resolve("Library/dpkg"));
        Files.write(jb.resolve("Library/dpkg/status"), "Package: fixture\nVersion: 1\n".getBytes(StandardCharsets.UTF_8));
        Files.createDirectories(jb.resolve("usr/bin"));
        Path outside = tmp.resolve("host-sentinel");
        byte[] original = "host file must remain unchanged".getBytes(StandardCharsets.UTF_8);
        Files.write(outside, original);
        Files.createSymbolicLink(jb.resolve("usr/bin/uicache.new"), outside);
        Files.createSymbolicLink(jb.resolve("Library/dpkg/status.new"), outside);
        SileoBootstrap.refreshManagedRuntime(root.toFile(), jb.toFile(), (f, mode, dir) -> { });
        check(Arrays.equals(original, Files.readAllBytes(outside)), "refresh staging must not follow guest .new links");
        check(Files.isRegularFile(jb.resolve("usr/bin/uicache")), "wrapper publication is complete");
        check(new String(Files.readAllBytes(jb.resolve("Library/dpkg/status")), StandardCharsets.UTF_8).contains("Package: firmware\n"), "virtual packages published");
    }
    private static void modes(Path tmp) throws Exception {
        Path root = tmp.resolve("root"), jb = root.resolve("private/var/jb");
        Files.createDirectories(jb);
        ByteArrayOutputStream tar = new ByteArrayOutputStream();
        entry(tar, "etc/sudoers.d", 0750, true);
        entry(tar, "etc/sudoers.d/example", 0644, false);
        tar.write(new byte[1024]);
        Map<Path, Integer> modes = new HashMap<>();
        SileoBootstrap.ModeSetter recorder = (f, mode, dir) -> modes.put(f.toPath(), mode);
        SileoBootstrap.extractTar(new ByteArrayInputStream(tar.toByteArray()), jb.toFile(), recorder);
        check(Integer.valueOf(0750).equals(modes.get(jb.resolve("etc/sudoers.d"))), "archive directory mode must survive child extraction");
        SileoBootstrap.refreshManagedRuntime(root.toFile(), jb.toFile(), recorder);
        check(Integer.valueOf(01777).equals(modes.get(jb.resolve("tmp"))), "guest tmp must preserve sticky bit");
    }
    private static void cancelled(Path tmp) throws Exception {
        byte[] data = new byte[]{1, 2, 3};
        AtomicBoolean cancelled = new AtomicBoolean();
        try {
            SileoDownload.fetch(items(data), tmp.toFile(), url -> new ByteArrayInputStream(data) {
                @Override public void close() { cancelled.set(true); }
            }, (done, total) -> { }, cancelled);
            throw new AssertionError("late cancellation must not publish readiness");
        } catch (InterruptedIOException expected) { }
        check(!SileoDownload.ready(tmp.toFile()), "cancelled request is not ready");
    }
    private static void singleFlight(Path tmp) throws Exception {
        byte[] data = new byte[]{1, 2, 3};
        List<SileoDownload.Item> inputs = items(data);
        CountDownLatch entered = new CountDownLatch(1), release = new CountDownLatch(1);
        AtomicReference<Throwable> failure = new AtomicReference<>();
        Thread first = new Thread(() -> {
            try {
                SileoDownload.fetch(inputs, tmp.toFile(), url -> {
                    entered.countDown();
                    try {
                        if (!release.await(5, TimeUnit.SECONDS)) throw new IOException("release timeout");
                    } catch (InterruptedException e) {
                        Thread.currentThread().interrupt();
                        throw new IOException(e);
                    }
                    return new ByteArrayInputStream(data);
                }, (done, total) -> { }, new AtomicBoolean());
            } catch (Throwable t) { failure.set(t); }
        });
        first.start();
        AtomicInteger opened = new AtomicInteger();
        boolean rejected = false;
        try {
            check(entered.await(5, TimeUnit.SECONDS), "first request opened input");
            try {
                SileoDownload.fetch(inputs, tmp.toFile(), url -> {
                    opened.incrementAndGet();
                    return new ByteArrayInputStream(data);
                }, (done, total) -> { }, new AtomicBoolean());
            } catch (IOException expected) { rejected = true; }
        } finally {
            release.countDown();
            first.join(6000);
        }
        check(rejected && opened.get() == 0, "second active download must not share staging");
        check(!first.isAlive() && failure.get() == null, "first request remains intact: " + failure.get());
        check(SileoDownload.ready(tmp.toFile()), "first request publishes readiness");
    }
    public static void main(String[] args) throws Exception {
        Path tmp = Files.createTempDirectory("rootless-refresh-review-");
        switch (args[0]) {
            case "staging": staging(tmp); break;
            case "modes": modes(tmp); break;
            case "cancel": cancelled(tmp); break;
            case "single-flight": singleFlight(tmp); break;
            default: throw new AssertionError("unknown case");
        }
        System.out.println("PASS rootless refresh " + args[0]);
    }
}
