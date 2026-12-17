// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.File;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.List;

public class GpuDriverTest {
    private static void checkAttempt(Gpu.Attempt a, Gpu.Driver driver, boolean small, boolean adapt, Gpu.Probe mode) {
        if (a.driver != driver || a.small != small || a.adapt != adapt || a.probe != mode)
            throw new AssertionError(a.name() + " / small=" + a.small + " / " + a.probe);
    }

    private static void checkAttempts() {
        List<Gpu.Driver> system = Arrays.asList(Gpu.Driver.SYSTEM);
        List<Gpu.Driver> bundled = Arrays.asList(Gpu.Driver.TURNIP, Gpu.Driver.SYSTEM, Gpu.Driver.PANVK);
        // All normal drivers, in the requested order, before any small-floor attempt.
        List<Gpu.Attempt> phone = Gpu.attempts(Device.PHONE, bundled, true, false);
        checkAttempt(phone.get(0), Gpu.Driver.TURNIP, false, false, Gpu.Probe.YES);
        checkAttempt(phone.get(1), Gpu.Driver.SYSTEM, false, false, Gpu.Probe.YES);
        checkAttempt(phone.get(2), Gpu.Driver.PANVK, false, false, Gpu.Probe.EXPERIMENTAL);
        checkAttempt(phone.get(3), Gpu.Driver.SYSTEM, true, true, Gpu.Probe.APPS);
        checkAttempt(phone.get(4), Gpu.Driver.TURNIP, true, false, Gpu.Probe.SERVICES);
        checkAttempt(phone.get(5), Gpu.Driver.SYSTEM, true, false, Gpu.Probe.SERVICES);
        checkAttempt(phone.get(6), Gpu.Driver.PANVK, true, false, Gpu.Probe.EXPERIMENTAL);
        // A package without the shim retains the wallpaper and camera path.
        List<Gpu.Attempt> bare = Gpu.attempts(Device.PHONE, system, false, false);
        if (bare.size() != 2) throw new AssertionError("unexpected attempt without shim");
        checkAttempt(bare.get(1), Gpu.Driver.SYSTEM, true, false, Gpu.Probe.SERVICES);
        checkAttempt(Gpu.attempts(Device.PHONE, system, true, true).get(0),
                Gpu.Driver.SYSTEM, false, false, Gpu.Probe.APPS);
        // Without opt-in all app-capable compatibility attempts remain in order.
        List<Gpu.Attempt> gpuOnly = Gpu.attempts(Device.PHONE, bundled, true, false, false);
        if (gpuOnly.size() != 5) throw new AssertionError("attempts without CPU drawing");
        for (Gpu.Attempt a : gpuOnly)
            if (a.probe.cpuRendering()) throw new AssertionError(a.name() + " draws on the CPU");
        checkAttempt(gpuOnly.get(3), Gpu.Driver.SYSTEM, true, true, Gpu.Probe.APPS);
        checkAttempt(gpuOnly.get(4), Gpu.Driver.PANVK, true, false, Gpu.Probe.EXPERIMENTAL);
        for (Device device : Device.values()) {
            for (boolean shim : new boolean[]{false, true}) {
                for (boolean apps : new boolean[]{false, true}) {
                    List<Gpu.Attempt> original = Gpu.attempts(device, bundled, shim, apps);
                    for (boolean allow : new boolean[]{false, true}) {
                        List<Gpu.Attempt> selected = Gpu.attempts(device, bundled, shim, apps, allow);
                        int i = 0;
                        for (Gpu.Attempt a : original) {
                            if (allow || !a.probe.cpuRendering())
                                checkAttempt(selected.get(i++), a.driver, a.small, a.adapt, a.probe);
                        }
                        if (i != selected.size()) throw new AssertionError(device + " unexpected fallback");
                    }
                }
            }
        }
        List<Gpu.Attempt> watch = Gpu.attempts(Device.WATCH, system, true, false);
        checkAttempt(watch.get(1), Gpu.Driver.SYSTEM, true, false, Gpu.Probe.APPS);
        checkAttempt(watch.get(2), Gpu.Driver.SYSTEM, true, true, Gpu.Probe.APPS);
        List<Gpu.Attempt> pad = Gpu.attempts(Device.PAD, system, false, false);
        if (pad.size() != 2) throw new AssertionError("iPad without adapter");
        checkAttempt(pad.get(0), Gpu.Driver.SYSTEM, false, false, Gpu.Probe.YES);
        checkAttempt(pad.get(1), Gpu.Driver.SYSTEM, true, false, Gpu.Probe.SERVICES);
        // An app-capable driver still wins over wallpaper-only acceleration.
        List<Gpu.Attempt> adapted = Gpu.attempts(Device.PAD, system, true, false);
        if (adapted.size() != 3) throw new AssertionError("iPad with adapter");
        checkAttempt(adapted.get(1), Gpu.Driver.SYSTEM, true, true, Gpu.Probe.APPS);
        checkAttempt(adapted.get(2), Gpu.Driver.SYSTEM, true, false, Gpu.Probe.SERVICES);
        checkAttempt(Gpu.attempts(Device.MAC, system, true, false).get(1),
                Gpu.Driver.SYSTEM, true, true, Gpu.Probe.YES);

        // Reuse only the bundled driver's known refusal; never bypass an
        // independently updated system driver or another driver's better mode.
        List<Gpu.Attempt> panvkSmall = Gpu.attempts(Device.PHONE,
                Arrays.asList(Gpu.Driver.PANVK, Gpu.Driver.SYSTEM, Gpu.Driver.TURNIP), true, false);
        Gpu.promoteRemembered(panvkSmall, Arrays.asList("panvk", "current", "small"), "current");
        checkAttempt(panvkSmall.get(0), Gpu.Driver.SYSTEM, false, false, Gpu.Probe.YES);
        checkAttempt(panvkSmall.get(1), Gpu.Driver.TURNIP, false, false, Gpu.Probe.YES);
        checkAttempt(panvkSmall.get(2), Gpu.Driver.SYSTEM, true, true, Gpu.Probe.APPS);
        checkAttempt(panvkSmall.get(3), Gpu.Driver.PANVK, true, false, Gpu.Probe.EXPERIMENTAL);
        checkAttempt(panvkSmall.get(4), Gpu.Driver.PANVK, false, false, Gpu.Probe.EXPERIMENTAL);

        List<Gpu.Attempt> systemAdapt = Gpu.attempts(Device.PHONE, system, true, false);
        Gpu.promoteRemembered(systemAdapt, Arrays.asList("system", "current", "adapt"), "current");
        checkAttempt(systemAdapt.get(0), Gpu.Driver.SYSTEM, false, false, Gpu.Probe.YES);

        // Stale stamps or an explicit/preferred driver ahead of the saved one are not overridden.
        List<Gpu.Attempt> stale = Gpu.attempts(Device.PHONE,
                Arrays.asList(Gpu.Driver.PANVK, Gpu.Driver.SYSTEM), true, false);
        Gpu.promoteRemembered(stale, Arrays.asList("panvk", "old", "small"), "current");
        checkAttempt(stale.get(0), Gpu.Driver.PANVK, false, false, Gpu.Probe.EXPERIMENTAL);

        List<Gpu.Attempt> overridden = Gpu.attempts(Device.PHONE,
                Arrays.asList(Gpu.Driver.SYSTEM, Gpu.Driver.PANVK), true, false);
        Gpu.promoteRemembered(overridden, Arrays.asList("panvk", "current", "small"), "current");
        checkAttempt(overridden.get(0), Gpu.Driver.SYSTEM, false, false, Gpu.Probe.YES);

        // A timeout cannot lock a bundled GPU into the reduced mode on the next boot.
        Gpu.Attempt smallAttempt = panvkSmall.get(3);
        if (!Gpu.formatRecord(smallAttempt, "current", true).equals("panvk\ncurrent\nsmall\n"))
            throw new AssertionError("expected persisted PanVK small mode");
        String afterTimeout = Gpu.formatRecord(smallAttempt, "current", false);
        if (!afterTimeout.equals("panvk\ncurrent\n"))
            throw new AssertionError("timeout must not persist reduced mode: " + afterTimeout);
        List<Gpu.Attempt> recovered = Gpu.attempts(Device.PHONE,
                Arrays.asList(Gpu.Driver.PANVK, Gpu.Driver.SYSTEM), true, false);
        Gpu.promoteRemembered(recovered, Arrays.asList(afterTimeout.trim().split("\n")), "current");
        checkAttempt(recovered.get(0), Gpu.Driver.PANVK, false, false, Gpu.Probe.EXPERIMENTAL);
        if (!Gpu.formatRecord(new Gpu.Attempt(Gpu.Driver.SYSTEM, true, true, Gpu.Probe.APPS),
                "current", true).equals("system\ncurrent\n"))
            throw new AssertionError("system driver mode cached without implementation identity");

    }

    private static void checkAttemptIdentity() {
        String current = Gpu.attemptStamp("install", "system", "soc-a|board-a", Device.PHONE,
                Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false);
        List<String> changed = Arrays.asList(
                Gpu.attemptStamp("install", "system", "soc-b|board-a", Device.PHONE,
                        Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false),
                Gpu.attemptStamp("replacement", "system", "soc-a|board-a", Device.PHONE,
                        Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false),
                Gpu.attemptStamp("install", "OTA", "soc-a|board-a", Device.PHONE,
                        Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false),
                Gpu.attemptStamp("install", "system", "soc-a|board-a", Device.PAD,
                        Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false),
                Gpu.attemptStamp("install", "system", "soc-a|board-a", Device.PHONE,
                        Gpu.DriverMode.SYSTEM, Gpu.TurnipMode.SAFE, false),
                Gpu.attemptStamp("install", "system", "soc-a|board-a", Device.PHONE,
                        Gpu.DriverMode.AUTO, Gpu.TurnipMode.UBWC, false),
                Gpu.attemptStamp("install", "system", "soc-a|board-a", Device.PHONE,
                        Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, true));
        for (String stamp : changed) {
            List<Gpu.Attempt> order = Gpu.attempts(Device.PHONE,
                    Arrays.asList(Gpu.Driver.PANVK, Gpu.Driver.SYSTEM), true, false);
            Gpu.promoteRemembered(order, Arrays.asList("panvk", current, "small"), stamp);
            checkAttempt(order.get(0), Gpu.Driver.PANVK, false, false, Gpu.Probe.EXPERIMENTAL);
        }
        List<Gpu.Attempt> valid = Gpu.attempts(Device.PHONE,
                Arrays.asList(Gpu.Driver.PANVK, Gpu.Driver.SYSTEM), true, false);
        Gpu.promoteRemembered(valid, Arrays.asList("panvk", current, "small"), current);
        checkAttempt(valid.get(0), Gpu.Driver.SYSTEM, false, false, Gpu.Probe.YES);
        checkAttempt(valid.get(1), Gpu.Driver.SYSTEM, true, true, Gpu.Probe.APPS);
        checkAttempt(valid.get(2), Gpu.Driver.PANVK, true, false, Gpu.Probe.EXPERIMENTAL);
        checkAttempt(valid.get(3), Gpu.Driver.PANVK, false, false, Gpu.Probe.EXPERIMENTAL);
        List<Gpu.Attempt> isolated = Gpu.attempts(Device.PHONE,
                Arrays.asList(Gpu.Driver.PANVK), false, false);
        Gpu.promoteRemembered(isolated, Arrays.asList("panvk", current, "small"), current);
        checkAttempt(isolated.get(0), Gpu.Driver.PANVK, true, false, Gpu.Probe.EXPERIMENTAL);
        checkAttempt(isolated.get(1), Gpu.Driver.PANVK, false, false, Gpu.Probe.EXPERIMENTAL);
        if (!Gpu.attemptStamp(null, "system", "soc-a|board-a", Device.PHONE,
                Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false).isEmpty()
                || !Gpu.attemptStamp("install", "unknown", "soc-a|board-a", Device.PHONE,
                        Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false).isEmpty())
            throw new AssertionError("unknown identity accepted");
        for (List<String> record : Arrays.asList(
                Arrays.asList("panvk", current),
                Arrays.asList("panvk", current, "unknown"),
                Arrays.asList("panvk", current, "small", "extra"),
                Arrays.asList("turnip", current, "small"),
                Arrays.asList("panvk", "", "small"))) {
            List<Gpu.Attempt> order = Gpu.attempts(Device.PHONE,
                    Arrays.asList(Gpu.Driver.PANVK, Gpu.Driver.SYSTEM), true, false);
            List<Gpu.Attempt> before = new java.util.ArrayList<>(order);
            Gpu.promoteRemembered(order, record, current);
            if (!order.equals(before)) throw new AssertionError("invalid record changed fallback");
        }
        List<Gpu.Attempt> order = Gpu.attempts(Device.PHONE,
                Arrays.asList(Gpu.Driver.SYSTEM), true, false);
        List<Gpu.Attempt> before = new java.util.ArrayList<>(order);
        Gpu.promoteRemembered(order, Arrays.asList("system", current, "small"), current);
        if (!order.equals(before)) throw new AssertionError("services-only mode bypassed app-capable attempts");
        if (!Gpu.formatRecord(order.get(order.size() - 1), current, true).equals("system\n" + current + "\n"))
            throw new AssertionError("CPU-only mode persisted");
        Gpu.promoteRemembered(order, Arrays.asList("system", "", "adapt"), "");
        if (!order.equals(before)) throw new AssertionError("empty identity reused");
    }

    private static void checkDriverPolicy() {
        String[][] envs = {
                {"TU_DEBUG=noubwc"},
                {"TU_DEBUG=", "FD_DEV_FEATURES=enable_tp_ubwc_flag_hint=1"},
                {"TU_DEBUG="},
                {"TU_DEBUG=sysmem,noubwc"}};
        File host = new File("libs", Gpu.HOST);
        for (Gpu.TurnipMode mode : Gpu.TurnipMode.values()) {
            Gpu.DriverPolicy policy = new Gpu.DriverPolicy(Device.WATCH, Gpu.DriverMode.AUTO, mode, false);
            // A newer selection belongs to the next boot, not this fallback chain.
            Gpu.DriverPolicy next = new Gpu.DriverPolicy(Device.PHONE, Gpu.DriverMode.SYSTEM,
                    Gpu.TurnipMode.values()[(mode.ordinal() + 1) % envs.length], true);
            String stamp = Gpu.attemptStamp("install", "system", "hardware", policy.device, policy.driver,
                    policy.turnip, policy.appsOnly);
            String changed = Gpu.attemptStamp("install", "system", "hardware", next.device, next.driver,
                    next.turnip, next.appsOnly);
            List<Gpu.Attempt> order = Gpu.attempts(policy.device,
                    Arrays.asList(Gpu.Driver.TURNIP, Gpu.Driver.SYSTEM, Gpu.Driver.PANVK), true, policy.appsOnly);
            List<String> turnip = new java.util.ArrayList<>(Arrays.asList(host.getPath(),
                    "--env", "IDROID_VULKAN_DRIVER_NAME=" + Gpu.TURNIP));
            for (String env : envs[mode.ordinal()]) turnip.addAll(Arrays.asList("--env", env));
            turnip.addAll(Arrays.asList("--driver", "libs"));
            for (Gpu.Attempt a : order) {
                List<String> cmd = a.command("libs", host, policy.turnip);
                if (a.driver == Gpu.Driver.TURNIP && !cmd.equals(turnip))
                    throw new AssertionError("fallback lost its Turnip policy: " + mode + " / " + cmd);
                if (a.driver == Gpu.Driver.SYSTEM && !cmd.equals(a.adapt
                        ? Arrays.asList(host.getPath(), "--adapt") : Arrays.asList(host.getPath())))
                    throw new AssertionError("system command changed");
                if (a.driver == Gpu.Driver.PANVK && !cmd.equals(Arrays.asList(host.getPath(),
                        "--env", "IDROID_VULKAN_DRIVER_NAME=" + Gpu.PANVK,
                        "--env", "PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=1",
                        "--env", "MESA_VK_ENABLE_SUBMIT_THREAD=1", "--driver", "libs")))
                    throw new AssertionError("PanVK command changed");
            }
            Gpu.Attempt small = order.get(3);
            checkAttempt(small, Gpu.Driver.TURNIP, true, false, Gpu.Probe.APPS);
            if (!Gpu.formatRecord(small, stamp, true).equals("turnip\n" + stamp + "\nsmall\n")
                    || !Gpu.formatRecord(small, stamp, false).equals("turnip\n" + stamp + "\n")
                    || !Gpu.formatRecord(small, "", true).equals("turnip\n"))
                throw new AssertionError("policy or failure eligibility lost in record");
            List<Gpu.Attempt> before = new java.util.ArrayList<>(order);
            Gpu.promoteRemembered(order, Arrays.asList("turnip", stamp, "small"), changed);
            if (!order.equals(before)) throw new AssertionError("next policy reused the previous mode");
            Gpu.promoteRemembered(order, Arrays.asList("turnip", stamp, "small"), "");
            if (!order.equals(before)) throw new AssertionError("unknown identity reused the previous mode");
        }
    }

    private static final class Child extends Process {
        final boolean alive;
        final int code;
        Child(boolean alive, int code) { this.alive = alive; this.code = code; }
        public java.io.InputStream getInputStream() { return null; }
        public java.io.InputStream getErrorStream() { return null; }
        public java.io.OutputStream getOutputStream() { return null; }
        public int waitFor() { return exitValue(); }
        public int exitValue() {
            if (alive) throw new IllegalThreadStateException("still running");
            return code;
        }
        public boolean isAlive() { return alive; }
        public void destroy() { throw new AssertionError("classification killed child"); }
    }

    private static void checkCapabilityRefusal(File home) throws Exception {
        File log = new File(home, "refusal");
        String floor = "reims-vgpu: Test GPU: the device is below the runtime's floor: it lacks feature\n"
                + "gpu-host: no graphics device (status 1)\n";
        try {
            Files.write(log.toPath(), floor.getBytes(java.nio.charset.StandardCharsets.UTF_8));
            if (!Gpu.capabilityRefused(new Child(false, 1), log, 0))
                throw new AssertionError("reported capability refusal not recognized");
            for (Process p : Arrays.asList(new Child(true, 1), new Child(false, 0),
                    new Child(false, 139), new Child(false, 143)))
                if (Gpu.capabilityRefused(p, log, 0))
                    throw new AssertionError("timeout or crash persisted a reduced mode");
            long from = log.length();
            Files.write(log.toPath(), "loader failed\n".getBytes(java.nio.charset.StandardCharsets.UTF_8),
                    java.nio.file.StandardOpenOption.APPEND);
            if (Gpu.capabilityRefused(new Child(false, 1), log, from))
                throw new AssertionError("previous attempt's log used");
            for (String reason : Arrays.asList("allocation failed", "driver refused", "cannot listen",
                    "log: " + floor, floor + "gpu-host: listening on @test\n")) {
                Files.write(log.toPath(), reason.getBytes(java.nio.charset.StandardCharsets.UTF_8));
                if (Gpu.capabilityRefused(new Child(false, 1), log, 0))
                    throw new AssertionError("transient startup failure persisted a reduced mode");
            }
            Files.delete(log.toPath());
            if (Gpu.capabilityRefused(new Child(false, 1), log, 0))
                throw new AssertionError("missing log accepted");
        } finally {
            Files.deleteIfExists(log.toPath());
        }
    }

    private static void checkFailedRecord(File home) throws Exception {
        File file = new File(home, "gpu-driver");
        Gpu.Attempt normal = new Gpu.Attempt(Gpu.Driver.PANVK, false, false, Gpu.Probe.EXPERIMENTAL);
        Gpu.Attempt small = new Gpu.Attempt(Gpu.Driver.PANVK, true, false, Gpu.Probe.EXPERIMENTAL);
        String saved = Gpu.formatRecord(small, "current", true);
        for (Gpu.Attempt a : Arrays.asList(normal,
                new Gpu.Attempt(Gpu.Driver.SYSTEM, false, false, Gpu.Probe.YES))) {
            Files.write(file.toPath(), saved.getBytes(java.nio.charset.StandardCharsets.UTF_8));
            Gpu.forgetFailed(home, a, "current");
            if (!new String(Files.readAllBytes(file.toPath()), java.nio.charset.StandardCharsets.UTF_8).equals(saved))
                throw new AssertionError("failed preflight erased another successful mode");
        }
        Gpu.forgetFailed(home, small, "other");
        if (!file.exists()) throw new AssertionError("failed preflight erased another identity");
        Gpu.forgetFailed(home, small, "current");
        if (file.exists()) throw new AssertionError("failed remembered mode still reused");
        if (!Gpu.formatRecord(small, "", true).equals("panvk\n"))
            throw new AssertionError("driver-only identity missing or reusable mode persisted");
        java.lang.reflect.Method remember = Gpu.class.getDeclaredMethod("remember",
                File.class, Gpu.Attempt.class, String.class, boolean.class);
        remember.setAccessible(true);
        remember.invoke(null, home, small, "", true);
        if (!Files.readAllLines(file.toPath()).equals(Arrays.asList("panvk")))
            throw new AssertionError("unidentified success did not update overlay driver");
        File args = new File(home, "gpu-host.args");
        Files.write(args.toPath(), Arrays.asList("-v"));
        remember.invoke(null, home, small, "current", true);
        if (!Files.readAllLines(file.toPath()).equals(Arrays.asList("panvk", "current")))
            throw new AssertionError("custom arguments retained a reduced mode");
        Files.delete(args.toPath());
        Files.write(file.toPath(), Arrays.asList("panvk"));
        Gpu.forgetFailed(home, small, "");
        if (file.exists()) throw new AssertionError("failed driver-only record kept");
    }

    private static void checkCacheReset(File home) throws Exception {
        File cache = new File(home, ".cache"), marker = new File(home, ".cache-version");
        Files.write(marker.toPath(), Arrays.asList("old"));
        Files.createFile(cache.toPath());
        try {
            Gpu.updateCaches(home, marker, Files.readAllLines(marker.toPath()), "new", "key");
            throw new AssertionError("invalid cache root accepted");
        } catch (java.io.IOException expected) {
            if (marker.exists()) throw new AssertionError("failed cleanup left a reusable marker");
        }
        Files.delete(cache.toPath());
        File rt = new File(cache, "reims-vgpu-rt"), mesa = new File(cache, "mesa");
        for (File f : Arrays.asList(rt, mesa)) {
            Files.createDirectories(f.toPath());
            Files.createFile(new File(f, "stale").toPath());
        }
        Gpu.updateCaches(home, marker, java.util.Collections.emptyList(), "new", "key");
        if (rt.exists() || mesa.exists() || !Files.readAllLines(marker.toPath()).equals(Arrays.asList("new", "key")))
            throw new AssertionError("cache retry");
        Files.createDirectory(rt.toPath());
        Files.createDirectory(mesa.toPath());
        Gpu.updateCaches(home, marker, Files.readAllLines(marker.toPath()), "again", "key");
        if (!rt.exists() || !mesa.exists() || !Files.readAllLines(marker.toPath()).equals(Arrays.asList("again", "key")))
            throw new AssertionError("same GPU inputs lost the cache on reinstall");
        Gpu.updateCaches(home, marker, Files.readAllLines(marker.toPath()), "changed", "other");
        if (rt.exists() || mesa.exists()) throw new AssertionError("different GPU inputs kept stale cache");
        Files.createDirectory(rt.toPath());
        Gpu.updateCaches(home, marker, Files.readAllLines(marker.toPath()), "unknown", null);
        if (marker.exists() || rt.exists()) throw new AssertionError("unknown GPU inputs accepted");
        Files.delete(cache.toPath());
    }

    public static void main(String[] args) throws Exception {
        if (!Gpu.cameraEnabled(true, Arrays.asList("gpu-host", "--driver", "turnip"))
                || Gpu.cameraEnabled(true, Arrays.asList("gpu-host", "--adapt"))
                || Gpu.cameraEnabled(true, Arrays.asList("gpu-host", "--env", "IDROID_VULKAN_ADAPT=1"))
                || Gpu.cameraEnabled(true, Arrays.asList("gpu-host", "--env", "IDROID_VULKAN_ADAPT="))
                || Gpu.cameraEnabled(true, Arrays.asList("gpu-host", "--env", "IDROID_VULKAN_ADAPT=0"))
                || !Gpu.cameraEnabled(true, Arrays.asList("gpu-host", "--env", "OTHER=1"))
                || !Gpu.cameraEnabled(true, Arrays.asList("gpu-host", "--env", "IDROID_VULKAN_ADAPT_OTHER=1"))
                || Gpu.cameraEnabled(false, Arrays.asList("gpu-host")))
            throw new AssertionError("camera follows effective host adaptation");
        if (Gpu.RefreshMode.AUTO.cap(144) != 144 || Gpu.RefreshMode.HZ120.cap(144) != 120
                || Gpu.RefreshMode.HZ120.cap(119.88f) != 119.88f || Gpu.RefreshMode.HZ120.cap(90) != 90
                || Gpu.RefreshMode.HZ120.cap(0) != 0 || Gpu.RefreshMode.HZ60.cap(120) != 60
                || Gpu.RefreshMode.HZ30.cap(60) != 30) throw new AssertionError("guest refresh cap");
        checkAttempts();
        checkAttemptIdentity();
        checkDriverPolicy();
        // At 8 GB there is no memory warning. The CPU result alone keeps the notice.
        if (!Gpu.Probe.SERVICES.cpuRendering() || !Gpu.Probe.NO_HOST.cpuRendering()
                || !Gpu.Probe.REFUSED.cpuRendering() || Gpu.Probe.YES.cpuRendering()
                || Gpu.Probe.EXPERIMENTAL.cpuRendering()
                || Gpu.Probe.APPS.cpuRendering()) throw new AssertionError("CPU performance notice");
        File home = Files.createTempDirectory("gpu-driver").toFile();
        File driver = new File(home, "gpu-driver"), log = new File(home, "gpu-host.log");
        File isp = new File(home, "root/System/Library/MediaCapture/ISP.mediacapture");
        try {
            checkCacheReset(home);
            checkCapabilityRefusal(home);
            checkFailedRecord(home);
            List<String> expected = new java.util.ArrayList<>(Arrays.asList(
                    "--gpu", "@dev.idroid.panel.gpu", "--gpu-only", "MercuryPosterExtension",
                    "--gpu-only", "CollectionsPoster"));
            if (!Gpu.serviceOptions(home, true, true).equals(expected)) throw new AssertionError("no ISP");
            List<String> noCapture = Arrays.asList("--gpu", "@dev.idroid.panel.gpu",
                    "--gpu-not", "cameracaptured");
            if (!Gpu.serviceOptions(home, false, true).equals(noCapture)) throw new AssertionError("no ISP, full");
            Files.createDirectories(isp.getParentFile().toPath());
            Files.createFile(isp.toPath());
            if (!Gpu.serviceOptions(home, true, false).equals(expected)) throw new AssertionError("off, restricted");
            if (!Gpu.serviceOptions(home, false, false).equals(noCapture)) throw new AssertionError("off, full");
            if (!Gpu.serviceOptions(home, false, true).equals(Arrays.asList("--gpu", "@dev.idroid.panel.gpu")))
                throw new AssertionError("on again, full");
            expected.addAll(Arrays.asList("--gpu-only", "cameracaptured"));
            if (!Gpu.serviceOptions(home, true, true).equals(expected)) throw new AssertionError("ISP preview");
            if (!Gpu.preferTurnip(null, "current", Device.PHONE, true)) throw new AssertionError("unstamped null home");
            if (!Gpu.preferTurnip(home, "current", Device.PHONE, true)) throw new AssertionError("unstamped soc");
            Files.write(driver.toPath(), Arrays.asList("system", "old"));
            if (!Gpu.preferTurnip(home, "current", Device.PHONE, true)) throw new AssertionError("upgrade from old system stamp");
            Files.write(driver.toPath(), Arrays.asList("system", "current"));
            if (Gpu.preferTurnip(home, "current", Device.PHONE, true)) throw new AssertionError("explicit system overrides soc");
            if (Gpu.preferTurnip(home, "current", Device.MAC)) throw new AssertionError("no log");
            Files.write(log.toPath(), Arrays.asList("reims-vgpu: device lost (rt-device-lost)"));
            if (!Gpu.preferTurnip(home, "current", Device.MAC)) throw new AssertionError("lost GPU");
            if (Gpu.preferTurnip(home, "new", Device.MAC)) throw new AssertionError("update");
            if (Gpu.preferTurnip(home, "current", Device.PHONE)) throw new AssertionError("phone");
            Files.write(driver.toPath(), Arrays.asList("turnip", "current"));
            if (!Gpu.preferTurnip(home, "current", Device.PHONE)) throw new AssertionError("remembered");
            Files.write(driver.toPath(), Arrays.asList("turnip", "current", "small"));
            if (!Gpu.preferTurnip(home, "current", Device.PHONE)) throw new AssertionError("remembered small");
            Files.write(driver.toPath(), Arrays.asList("system", "current", "adapt"));
            if (!Gpu.preferTurnip(home, "current", Device.MAC)) throw new AssertionError("lost adapted GPU");
            String stack = Gpu.attemptStamp("install", "system", "soc|board", Device.MAC,
                    Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false);
            Files.write(driver.toPath(), Arrays.asList("system", stack));
            for (Gpu.TurnipMode mode : Gpu.TurnipMode.values()) {
                String next = Gpu.attemptStamp("install", "system", "soc|board", Device.MAC,
                        Gpu.DriverMode.AUTO, mode, false);
                if (!Gpu.preferTurnip(home, next, Device.MAC, false))
                    throw new AssertionError("unused next-boot Turnip policy discarded system loss");
            }
            for (String next : Arrays.asList(
                    Gpu.attemptStamp("new-install", "system", "soc|board", Device.MAC,
                            Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false),
                    Gpu.attemptStamp("install", "new-system", "soc|board", Device.MAC,
                            Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false),
                    Gpu.attemptStamp("install", "system", "new-soc|board", Device.MAC,
                            Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false),
                    Gpu.attemptStamp("install", "system", "soc|board", Device.PHONE,
                            Gpu.DriverMode.AUTO, Gpu.TurnipMode.SAFE, false), "")) {
                if (Gpu.preferTurnip(home, next, Device.MAC, false))
                    throw new AssertionError("device loss reused across another actual stack");
            }
            Files.write(driver.toPath(), Arrays.asList("panvk", "current"));
            if (Gpu.preferTurnip(home, "current", Device.PHONE)) throw new AssertionError("panvk");
        } finally {
            for (File f = isp; !f.equals(home); f = f.getParentFile()) Files.deleteIfExists(f.toPath());
            Files.deleteIfExists(log.toPath());
            Files.deleteIfExists(driver.toPath());
            Files.delete(home.toPath());
        }
    }
}
