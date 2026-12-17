// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.concurrent.CountDownLatch;

public final class RootlessRestartTest {
    private RootlessRestartTest() { }
    private static void need(boolean ok, String message) {
        if (!ok) throw new AssertionError(message);
        System.out.println("PASS " + message);
    }
    private static void request(File dir, String token) throws Exception {
        Files.write(new File(dir, "reboot-request").toPath(), token.getBytes(StandardCharsets.US_ASCII));
    }
    public static void main(String[] args) throws Exception {
        File lease = new File(args[0], "root/private/var/mobile/Media/iDroidInbox/.installer-lock");
        Files.createDirectories(lease.getParentFile().toPath());
        Files.write(lease.toPath(), new byte[2]);
        String javaBin = new File(System.getProperty("java.home"), "bin/java").getPath();
        Process holder = new ProcessBuilder(javaBin, "-cp", System.getProperty("java.class.path"),
                "dev.idroid.panel.RootlessLeaseHolder", lease.getPath()).inheritIO().start();
        File ready = new File(lease.getPath()+".ready"), release = new File(lease.getPath()+".release");
        File idle = new File(lease.getPath()+".idle"), stop = new File(lease.getPath()+".stop");
        File begin = new File(lease.getPath()+".begin"), busy = new File(lease.getPath()+".busy");
        await(ready, holder);
        try {
        File dir = new File(args[0], "root/private/var/idroid");
        Context context = new Context(new File(args[0]));
        RootlessRestart.newBoot(dir);
        String first = new String(Files.readAllBytes(new File(dir, "boot-session").toPath()), StandardCharsets.US_ASCII);
        need(RootlessRestart.claim(dir) == null, "no request means no restart");
        request(dir, first);
        need(first.equals(RootlessRestart.claim(dir)), "current boot request is accepted");
        need(new File(dir, "reboot-claimed").isFile() && !new File(dir, "reboot-request").exists(),
                "accepted request remains durable until its boot ends");
        need(first.equals(RootlessRestart.claim(dir)), "app observer restart recovers the durable claim");
        CountDownLatch waiting = new CountDownLatch(1), releaseWorker = new CountDownLatch(1);
        java.util.concurrent.atomic.AtomicReference<Throwable> delayedFailure = new java.util.concurrent.atomic.AtomicReference<>();
        Thread delayed = new Thread(() -> {
            waiting.countDown();
            try { releaseWorker.await(); } catch (InterruptedException e) { throw new AssertionError(e); }
            need(!Kernel.restartPhone(context, first), "old delayed request cannot stop a replacement guest");
        });
        delayed.setUncaughtExceptionHandler((thread, error) -> delayedFailure.set(error));
        delayed.start(); waiting.await();
        RootlessRestart.newBoot(dir);
        releaseWorker.countDown(); delayed.join();
        if (delayedFailure.get() != null) throw new AssertionError(delayedFailure.get().getMessage(), delayedFailure.get());
        need(Kernel.restarts == 0, "stale request never reaches process shutdown");
        request(dir, first);
        need(RootlessRestart.claim(dir) == null, "stale published token is not a new session request");
        String second = new String(Files.readAllBytes(new File(dir, "boot-session").toPath()), StandardCharsets.US_ASCII);
        request(dir, second);
        need(second.equals(RootlessRestart.claim(dir)), "new boot can accept its own request");
        Files.write(begin.toPath(), new byte[0]); await(busy, holder);
        need(!Kernel.restartPhone(context, second) && Kernel.restarts == 0,
                "package restart retains its claim while another installer holds the lease");
        need(RootlessRestart.current(dir, second), "busy installer leaves the accepted request recoverable");
        Files.write(release.toPath(), new byte[0]); await(idle, holder);
        Installer.pending = true;
        need(!Kernel.restartPhone(context, second) && Kernel.restarts == 0,
                "queued Android import prevents a package restart");
        Installer.pending = false;
        need(Kernel.restartPhone(context, second) && Kernel.restarts == 1, "current session reaches the real restart guard");
        need(!RootlessRestart.current(dir, second), "ending the old boot retires its request");
        request(dir, "restart\n");
        need(RootlessRestart.claim(dir) == null, "unscoped legacy marker cannot restart a guest");
        Files.delete(new File(dir, "boot-session").toPath());
        Files.createSymbolicLink(new File(dir, "boot-session").toPath(), new File(dir, "reboot-request").toPath());
        need(RootlessRestart.claim(dir) == null, "symlink cannot impersonate the boot session");
        System.out.println("rootless restart ownership passed");
        } finally {
            Files.write(begin.toPath(), new byte[0]);
            Files.write(release.toPath(), new byte[0]);
            Files.write(stop.toPath(), new byte[0]);
            if (!holder.waitFor(5, java.util.concurrent.TimeUnit.SECONDS)) holder.destroyForcibly();
        }
    }
    private static void await(File file, Process child) throws Exception {
        long limit = System.nanoTime()+java.util.concurrent.TimeUnit.SECONDS.toNanos(5);
        while (!file.isFile()) {
            need(child.isAlive(), "lease holder remains alive");
            if (System.nanoTime()>limit) throw new AssertionError("lease holder readiness timeout");
            Thread.sleep(10);
        }
    }
}

final class RootlessLeaseHolder {
    private RootlessLeaseHolder() { }
    public static void main(String[] args) throws Exception {
        File gate = new File(args[0]);
        try (java.nio.channels.FileChannel channel = java.nio.channels.FileChannel.open(gate.toPath(),
                java.nio.file.StandardOpenOption.READ, java.nio.file.StandardOpenOption.WRITE);
             java.nio.channels.FileLock participant = channel.lock(1, 1, false)) {
            Files.write(new File(args[0]+".ready").toPath(), new byte[0]);
            while (!new File(args[0]+".begin").isFile()) Thread.sleep(10);
            try (java.nio.channels.FileLock busy = channel.lock(0, 1, false)) {
                Files.write(new File(args[0]+".busy").toPath(), new byte[0]);
                while (!new File(args[0]+".release").isFile()) Thread.sleep(10);
            }
            Files.write(new File(args[0]+".idle").toPath(), new byte[0]);
            while (!new File(args[0]+".stop").isFile()) Thread.sleep(10);
        }
    }
}
