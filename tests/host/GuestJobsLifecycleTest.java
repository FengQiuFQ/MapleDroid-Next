// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.Context;
import android.util.Log;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.concurrent.TimeUnit;

/** Only the started child's wait/signal APIs are fixtures, not the install/wait control flow. */
public final class GuestJobsLifecycleTest {
    static Process next;
    static boolean startFailure;
    static int starts;
    private static Path output;
    private static int passed;

    private static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }

    private static final class Child extends Process {
        boolean alive = true;
        boolean interruptWait;
        boolean neverStops;
        int normalExitAt = 3;
        int stopExitAt = 3;
        int cleanupInterrupts;
        int waits, stopWaits, forces;
        int status;
        long previousStopWait = Long.MAX_VALUE;
        Path cache;

        private void exit() {
            alive = false;
            if (cache != null) {
                try {
                    // Model the child's final atomic rewrite, immediately before confirmed exit.
                    Files.write(cache, AppleServicesEnabler.Bplist.write(document(false)));
                } catch (IOException e) {
                    throw new AssertionError(e);
                }
            }
        }

        @Override public boolean waitFor(long timeout, TimeUnit unit) throws InterruptedException {
            long nanos = unit.toNanos(timeout);
            check(nanos > 0, "non-positive wait");
            if (!alive) return true;
            if (forces == 0) {
                if (Thread.interrupted() || interruptWait) {
                    interruptWait = false;
                    throw new InterruptedException("boot canceled");
                }
                if (++waits >= normalExitAt) exit();
            } else {
                check(nanos <= previousStopWait, "cleanup reset its deadline after an interrupt");
                check(nanos <= TimeUnit.SECONDS.toNanos(2), "cleanup wait exceeds production bound");
                previousStopWait = nanos;
                stopWaits++;
                if (cleanupInterrupts-- > 0) throw new InterruptedException("cleanup interrupted");
                if (neverStops) TimeUnit.NANOSECONDS.sleep(nanos);
                else if (stopWaits >= stopExitAt) exit();
            }
            return !alive;
        }

        @Override public boolean isAlive() { return alive; }
        @Override public int exitValue() {
            if (alive) throw new IllegalThreadStateException("child still running");
            return status;
        }
        @Override public Process destroyForcibly() {
            forces++;
            check(forces == 1, "signaled the child repeatedly");
            if (stopExitAt == 0 && !neverStops) exit();
            return this;
        }
        @Override public void destroy() { throw new AssertionError("graceful signal is not exit confirmation"); }
        @Override public int waitFor() { throw new AssertionError("unbounded waitFor"); }
        @Override public InputStream getInputStream() { throw new AssertionError("silent stdout must not block completion"); }
        @Override public InputStream getErrorStream() { throw new AssertionError("silent stderr must not block completion"); }
        @Override public OutputStream getOutputStream() { throw new AssertionError("stdin is not a completion signal"); }
    }

    private static Map<String, Object> document(boolean original) {
        Map<String, Object> jobs = new LinkedHashMap<>();
        if (original) {
            Map<String, Object> job = new LinkedHashMap<>();
            job.put("Label", "com.apple.amsengagementd");
            job.put("RunAtLoad", Boolean.TRUE);
            job.put("MachServices", java.util.Collections.singletonMap("example.endpoint", Boolean.TRUE));
            jobs.put("native", job);
        }
        Map<String, Object> doc = new LinkedHashMap<>();
        doc.put("LaunchDaemons", jobs);
        doc.put("last-writer", original ? "firmware fixture" : "fwprep fixture");
        return doc;
    }

    private static boolean await(Child child, int seconds, int stopMillis) throws Exception {
        Method method = GuestFiles.class.getDeclaredMethod("awaitDaemonJob", Process.class, int.class, int.class);
        method.setAccessible(true);
        try {
            return (Boolean) method.invoke(null, child, seconds, stopMillis);
        } catch (InvocationTargetException e) {
            throw new AssertionError("production wait threw", e.getCause());
        }
    }

    private static void install(Child child, String mode) throws Exception {
        Path files = Files.createTempDirectory(output, mode + "-");
        Path root = files.resolve("root");
        Path xpc = root.resolve("System/Library/xpc");
        Files.createDirectories(xpc);
        Path lib = files.resolve("native");
        Files.createDirectories(lib);
        if (!mode.equals("missing-helper")) Files.write(lib.resolve("libfwprep.so"), new byte[]{0});
        Path original = xpc.resolve("launchd.plist.orig");
        byte[] source = AppleServicesEnabler.Bplist.write(document(true));
        Files.write(original, source);
        Path cache = xpc.resolve("launchd.plist");
        Files.write(cache, AppleServicesEnabler.Bplist.write(document(false)));
        Path disabled = root.resolve("private/var/db/com.apple.xpc.launchd/disabled.plist");
        Files.createDirectories(disabled.getParent());
        byte[] deny = AppleServicesEnabler.Bplist.write(
                java.util.Collections.singletonMap("com.apple.amsengagementd", Boolean.TRUE));
        Files.write(disabled, deny);
        byte[] previous = Files.readAllBytes(cache);
        child.cache = cache;
        next = child;
        starts = 0;
        startFailure = mode.equals("start-failure");
        if (mode.equals("pre-interrupted")) Thread.currentThread().interrupt();
        GuestFiles.install(new Context(lib.toString()), root.toFile(), false);
        boolean interrupted = Thread.interrupted();
        Path stamp = xpc.resolve(".appleservices.enabled");
        // This assertion fails against 50757dbc's interrupt path before any new helper is needed.
        check(!Files.exists(stamp) || !child.alive, "cache stamped while fwprep still alive");
        boolean skip = child.neverStops || startFailure || mode.equals("missing-helper")
                || child.status != 0 || mode.contains("interrupted");
        check(Files.exists(stamp) != skip, "wrong cache recovery gate: " + mode);
        if (skip) check(Arrays.equals(previous, Files.readAllBytes(cache)), "unsafe recovery touched the cache");
        else {
            @SuppressWarnings("unchecked") Map<String, Object> doc =
                    (Map<String, Object>) AppleServicesEnabler.Bplist.read(Files.readAllBytes(cache));
            @SuppressWarnings("unchecked") Map<String, Object> jobs = (Map<String, Object>) doc.get("LaunchDaemons");
            check(jobs.containsKey("native"), "late child rewrite lost the restored native job");
        }
        check(Arrays.equals(deny, Files.readAllBytes(disabled)), "user choice changed");
        check(Arrays.equals(source, Files.readAllBytes(original)), "firmware original changed");
        check(interrupted == (mode.contains("interrupted") || mode.equals("unkillable")),
                "lost or invented caller interruption: " + mode);
        check(starts == (mode.equals("missing-helper") ? 0 : 1), "spawned or stopped an unrelated process");
    }

    private static void staleCleanup(String mode, Child child) throws Exception {
        Path files = Files.createTempDirectory(output, mode + "-");
        Path root = files.resolve("root");
        Path xpc = root.resolve("System/Library/xpc");
        Files.createDirectories(xpc);
        Path lib = files.resolve("native");
        Files.createDirectories(lib);
        boolean missing = mode.equals("missing-helper-stale");
        boolean live = mode.equals("live-child-stale");
        if (!missing) Files.write(lib.resolve("libfwprep.so"), new byte[]{0});
        Map<String, Object> doc = document(false);
        @SuppressWarnings("unchecked") Map<String, Object> jobs = (Map<String, Object>) doc.get("LaunchDaemons");
        Map<String, Object> sapd = new LinkedHashMap<>();
        sapd.put("Label", "org.idroid.sapd");
        sapd.put("RunAtLoad", Boolean.TRUE);
        sapd.put("KeepAlive", Boolean.TRUE);
        jobs.put("/System/Library/LaunchDaemons/org.idroid.sapd.plist", sapd);
        Path cache = xpc.resolve("launchd.plist");
        Files.write(cache, AppleServicesEnabler.Bplist.write(doc));
        Path original = xpc.resolve("launchd.plist.orig");
        Files.write(original, AppleServicesEnabler.Bplist.write(document(true)));
        Path disabled = root.resolve("private/var/db/com.apple.xpc.launchd/disabled.plist");
        Files.createDirectories(disabled.getParent());
        Files.write(disabled, AppleServicesEnabler.Bplist.write(
                java.util.Collections.singletonMap("com.apple.amsengagementd", Boolean.TRUE)));
        Path stamp = xpc.resolve(".appleservices.enabled");
        Files.write(stamp, new byte[]{1, 2, 3});
        Path[] protectedFiles = {original, disabled, stamp};
        byte[][] before = new byte[protectedFiles.length][];
        for (int i = 0; i < before.length; i++) before[i] = Files.readAllBytes(protectedFiles[i]);
        byte[] previous = Files.readAllBytes(cache);
        next = child;
        starts = 0;
        startFailure = mode.equals("start-failure-stale");
        child.neverStops = live;
        child.interruptWait = live;
        GuestFiles.install(new Context(lib.toString()), root.toFile(), false);
        check(Thread.interrupted() == live, "no-child cleanup changed interruption");
        if (live) check(Arrays.equals(previous, Files.readAllBytes(cache)), "cleanup ran while started child is alive");
        else check(Arrays.equals(AppleServicesEnabler.Bplist.write(document(false)), Files.readAllBytes(cache)),
                "stale sapd job survived without a child");
        for (int i = 0; i < before.length; i++)
            check(Arrays.equals(before[i], Files.readAllBytes(protectedFiles[i])), "cleanup advanced native/user state");
        check(starts == (missing ? 0 : 1), "unexpected process start");
        check(child.forces == (live ? 1 : 0), "signaled a child that never started");
        check(child.alive, "unconfirmed child fixture unexpectedly exited");
    }

    private static void test(String name) throws Exception {
        Log.messages.clear();
        check(!Thread.interrupted(), "previous test leaked an interrupt");
        Child child = new Child();
        switch (name) {
            case "silent-normal": install(child, name); check(child.forces == 0, "killed successful child"); break;
            case "exit-failure":
                child.status = 7;
                install(child, name);
                check(Log.messages.toString().contains("fwprep job failed"), "exit failure was hidden");
                break;
            case "interrupted-install":
                child.interruptWait = true;
                child.status = 137;
                install(child, name);
                check(child.forces == 1 && child.stopWaits == 3, "did not await delayed forced exit");
                check(Log.messages.toString().contains("fwprep job failed"), "terminated exit failure was hidden");
                break;
            case "pre-interrupted": install(child, name); break;
            case "missing-helper":
            case "start-failure": install(child, name); check(child.forces == 0, "killed a child not started"); break;
            case "missing-helper-stale":
            case "start-failure-stale":
            case "live-child-stale": staleCleanup(name, child); break;
            case "unkillable":
                child.interruptWait = true;
                child.neverStops = true;
                install(child, name);
                check(Log.messages.toString().contains("skipping Apple Services"), "deadline failure hidden");
                break;
            case "already-exited":
                child.alive = false;
                check(await(child, 0, 0) && child.forces == 0, "already-exited child was signaled");
                break;
            case "timeout-delayed":
                check(!await(child, 0, 500) && !child.alive && child.forces == 1 && child.stopWaits == 3,
                        "canceled job was accepted or returned before exit");
                check(Log.messages.toString().contains("timed out"), "timeout hidden");
                break;
            case "timeout-immediate":
                child.stopExitAt = 0;
                check(!await(child, 0, 0) && !child.alive && child.forces == 1 && child.stopWaits == 0,
                        "immediate termination must still skip recovery");
                break;
            case "cleanup-interrupted":
                child.cleanupInterrupts = 2;
                check(!await(child, 0, 500) && !child.alive && child.stopWaits == 3 && Thread.interrupted(),
                        "cleanup did not finish with the real interrupt preserved");
                break;
            case "deadline":
                child.neverStops = true;
                check(!await(child, 0, 10) && child.alive && child.forces == 1, "failed to bound cleanup");
                break;
            case "interrupt-deadline":
                child.cleanupInterrupts = Integer.MAX_VALUE;
                check(!await(child, 0, 10) && child.alive && Thread.interrupted(), "interrupts reset cleanup budget");
                break;
            default: throw new AssertionError("unknown test: " + name);
        }
        check(!Thread.interrupted(), "test leaked an interruption: " + name);
        System.out.println("PASS " + name);
        passed++;
    }

    public static void main(String[] args) throws Exception {
        if (args[0].equals("install")) {
            GuestFiles.install(new Context(args[1]), new File(args[2]), false);
            for (String line : Log.messages) System.out.println(line);
            return;
        }
        output = new File(args[0]).toPath();
        Files.createDirectories(output);
        String[] names = {"silent-normal", "exit-failure", "interrupted-install", "pre-interrupted",
                "missing-helper", "start-failure", "unkillable", "already-exited", "timeout-delayed",
                "timeout-immediate", "cleanup-interrupted", "deadline", "interrupt-deadline",
                "missing-helper-stale", "start-failure-stale", "live-child-stale"};
        if (args.length > 1) test(args[1]);
        else for (String name : names) test(name);
        System.out.println(passed + " child lifecycle cases passed");
    }
}
