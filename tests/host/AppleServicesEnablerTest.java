// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.attribute.FileTime;
import java.util.Arrays;
import java.util.Map;

/** Host-file tests of the complete production class. No guest process is executed. */
public final class AppleServicesEnablerTest {
    private static final String LABEL = "com.apple.amsengagementd";
    private static final String SAPD = "/System/Library/LaunchDaemons/org.idroid.sapd.plist";
    private final Path root;
    private final Path xpc;
    private final Path cache;
    private final Path original;
    private final Path disabled;
    private final Path stamp;

    private AppleServicesEnablerTest(Path root) {
        this.root = root;
        xpc = root.resolve("System/Library/xpc");
        cache = xpc.resolve("launchd.plist");
        original = xpc.resolve("launchd.plist.orig");
        disabled = root.resolve("private/var/db/com.apple.xpc.launchd/disabled.plist");
        stamp = xpc.resolve(".appleservices.enabled");
    }

    private static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }

    @SuppressWarnings("unchecked")
    private static Map<Object, Object> dict(Object value) {
        check(value instanceof Map, "expected a dictionary");
        return (Map<Object, Object>) value;
    }

    private static Object read(Path path) throws IOException {
        return AppleServicesEnabler.Bplist.read(Files.readAllBytes(path));
    }

    private Map<Object, Object> jobs() throws IOException {
        return dict(dict(read(cache)).get("LaunchDaemons"));
    }

    private Map<Object, Object> find(String label) throws IOException {
        for (Object raw : jobs().values()) {
            if (raw instanceof Map && label.equals(dict(raw).get("Label"))) return dict(raw);
        }
        throw new AssertionError("native job missing: " + label);
    }

    private void enable() { AppleServicesEnabler.ensureEnabled(root.toFile()); }

    private void restored() throws IOException {
        Map<Object, Object> job = find(LABEL);
        for (String eager : new String[]{"RunAtLoad", "KeepAlive", "LaunchEvents"}) {
            check(!job.containsKey(eager), "native job became eager: " + eager);
        }
        check(dict(job.get("MachServices")).get("test.endpoint").equals(Boolean.TRUE),
                "MachServices were lost");
        check(jobs().containsKey("/System/Library/LaunchDaemons/dev.idroid.test.plist"),
                "existing Next job lost");
        check(find("example.unrelated").get("KeepAlive").equals(Boolean.TRUE),
                "unrelated live job changed");
        check(!jobs().containsKey("example.not-selected"), "unselected original job restored");
    }

    private void noSapd() throws IOException {
        check(!jobs().containsKey(SAPD), "missing sapd-ios still has a launchd job (KeepAlive loop)");
    }

    private void codec() throws IOException {
        Object decoded = read(root.resolve("codec.bplist"));
        Files.write(root.resolve("roundtrip.bplist"), AppleServicesEnabler.Bplist.write(decoded));
    }

    private void malformed(String fixture) throws IOException {
        try {
            AppleServicesEnabler.Bplist.read(Files.readAllBytes(root.resolve(fixture + ".bplist")));
        } catch (IOException expected) {
            return;
        }
        throw new AssertionError("malformed binary plist accepted: " + fixture);
    }

    private void unchangedOnSourceError() throws IOException {
        byte[] live = Files.exists(cache) ? Files.readAllBytes(cache) : null;
        byte[] deny = Files.readAllBytes(disabled);
        enable();
        check(!Files.exists(stamp), "failed/missing source was stamped");
        check(Arrays.equals(deny, Files.readAllBytes(disabled)), "disabled choices changed on source error");
        check(live == null ? !Files.exists(cache) : Arrays.equals(live, Files.readAllBytes(cache)),
                "live cache changed on source error");
    }

    private void repeat() throws IOException {
        enable();
        Path[] paths = {cache, original, disabled, stamp};
        byte[][] before = new byte[paths.length][];
        FileTime fixed = FileTime.fromMillis(1234567890000L);
        for (int i = 0; i < paths.length; i++) {
            before[i] = Files.readAllBytes(paths[i]);
            Files.setLastModifiedTime(paths[i], fixed);
        }
        enable();
        for (int i = 0; i < paths.length; i++) {
            check(Arrays.equals(before[i], Files.readAllBytes(paths[i])), "second boot changed " + paths[i]);
            check(Files.getLastModifiedTime(paths[i]).equals(fixed), "second boot rewrote " + paths[i]);
        }
    }

    private void explicitDisabled() throws IOException {
        byte[] before = Files.readAllBytes(disabled);
        enable();
        check(Arrays.equals(before, Files.readAllBytes(disabled)),
                "an existing explicit true/false override was deleted");
    }

    private void staleSapdWithoutOriginal(String test) throws IOException {
        enable();
        check(jobs().containsKey(SAPD), "present sapd fixture was not registered");
        byte[] source = Files.readAllBytes(original);
        byte[] choice = Files.readAllBytes(disabled);
        byte[] previousStamp = Files.readAllBytes(stamp);
        Map<Object, Object> previous = jobs();
        previous.remove(SAPD);
        byte[] nativeJobs = AppleServicesEnabler.Bplist.write(previous);
        Files.delete(root.resolve("usr/libexec/sapd-ios"));
        Files.delete(original);
        if (test.equals("stale_sapd_bad_original")) Files.write(original, new byte[]{0});
        if (test.equals("stale_sapd_unreadable_original")) Files.createDirectory(original);
        enable();
        noSapd();
        check(Arrays.equals(nativeJobs, AppleServicesEnabler.Bplist.write(jobs())),
                "source failure changed a native or unrelated job");
        check(Arrays.equals(previousStamp, Files.readAllBytes(stamp)), "incomplete native restore was stamped");
        check(Arrays.equals(choice, Files.readAllBytes(disabled)), "sapd cleanup changed user choice");
        if (Files.exists(original)) Files.delete(original);
        Files.write(original, source);
        enable();
        restored();
        noSapd();
    }

    // Host-only, deterministic fault injection at the real cache FileOutputStream.
    // It flips the separately supplied file after the job decision, before stamping.
    private final class SapdChange extends SecurityManager {
        final boolean remove;
        boolean changed;
        SapdChange(boolean remove) { this.remove = remove; }
        @Override public void checkPermission(java.security.Permission permission) {}
        @Override public void checkWrite(String path) {
            if (changed || !path.equals(cache.toString() + ".as.tmp")) return;
            changed = true;
            Path sapd = root.resolve("usr/libexec/sapd-ios");
            try {
                if (remove) Files.delete(sapd);
                else {
                    Files.createDirectories(sapd.getParent());
                    Files.write(sapd, new byte[]{0});
                    check(sapd.toFile().setExecutable(true), "fixture executable bit");
                }
            } catch (IOException e) {
                throw new AssertionError(e);
            }
        }
    }

    private void sapdChangesDuringWrite(boolean initiallyPresent) throws IOException {
        SapdChange change = new SapdChange(initiallyPresent);
        SecurityManager previous = System.getSecurityManager();
        try {
            System.setSecurityManager(change);
            enable();
        } finally {
            System.setSecurityManager(previous);
        }
        check(change.changed, "fault did not run at the actual cache write");
        check(jobs().containsKey(SAPD) == initiallyPresent, "job did not use the sampled availability");
        String state = new String(Files.readAllBytes(stamp), StandardCharsets.UTF_8);
        check(state.contains(initiallyPresent ? "\nsapd\n" : "\nno-sapd\n"),
                "stamp resampled sapd after the cache decision");
        enable();
        check(jobs().containsKey(SAPD) != initiallyPresent, "next boot missed the changed sapd availability");
        restored();
    }

    private void sapdHome(String test) throws IOException {
        Path home = root.resolve("private/var/tmp/sapd-home");
        enable();
        noSapd();
        restored();
        String log = new String(Files.readAllBytes(root.getParent().resolve("fwprep-job.log")), StandardCharsets.UTF_8);
        check(log.contains("sapd home unavailable"), "sapd home failure was hidden");
        if (test.equals("sapd_home_parent_file")) Files.delete(home.getParent());
        else Files.delete(home);
        Files.createDirectories(home);
        enable();
        check(jobs().containsKey(SAPD), "sapd home repair was not retried");
        restored();
    }

    private Path sapdCache() {
        return root.resolve("private/var/tmp/sapd-home/Library/Caches/ipatool/sap/apple-assets-v2");
    }

    private final class CacheDenied extends SecurityManager {
        boolean denied;
        @Override public void checkPermission(java.security.Permission permission) {}
        @Override public void checkWrite(String path) {
            String cachePath = sapdCache().toString();
            if (path.equals(cachePath) || path.startsWith(cachePath + File.separator)) {
                denied = true;
                throw new SecurityException("synthetic asset cache write denied");
            }
        }
    }

    private void sapdCacheBlocked(String test) throws IOException {
        Path directory = sapdCache();
        byte[] originalBytes = Files.readAllBytes(original);
        byte[] choices = Files.readAllBytes(disabled);
        if (test.equals("sapd_cache_stale") || test.equals("sapd_cache_bad_original")) {
            enable();
            check(jobs().containsKey(SAPD), "initial sapd job not registered");
            if (Files.exists(directory)) Files.delete(directory);
            if (test.equals("sapd_cache_bad_original")) Files.write(original, new byte[]{0});
        }
        byte[] source = Files.readAllBytes(original);
        Path obstacle = test.equals("sapd_cache_parent_file") ? directory.getParent() : directory;
        Files.createDirectories(obstacle.getParent());
        byte[] input = "synthetic runtime input, never loaded".getBytes(StandardCharsets.US_ASCII);
        Path target = root.resolve("separate-cache");
        if (test.equals("sapd_cache_symlink")) {
            Files.createDirectory(target);
            Files.write(target.resolve("unchanged"), input);
            Files.createSymbolicLink(obstacle, target);
        } else if (test.equals("sapd_cache_denied")) {
            Files.createDirectory(directory);
        } else {
            Files.write(obstacle, input);
        }
        CacheDenied denied = new CacheDenied();
        SecurityManager previous = System.getSecurityManager();
        try {
            if (test.equals("sapd_cache_denied")) System.setSecurityManager(denied);
            enable();
        } finally {
            System.setSecurityManager(previous);
        }
        check(!jobs().containsKey(SAPD), "unusable asset cache still registered a persistent sapd job");
        if (test.equals("sapd_cache_denied")) check(denied.denied, "cache write denial was not exercised");
        else if (test.equals("sapd_cache_symlink")) {
            check(Arrays.equals(input, Files.readAllBytes(target.resolve("unchanged"))), "symlink target input changed");
            try (java.util.stream.Stream<Path> paths = Files.list(target)) {
                check(paths.count() == 1, "cache preparation wrote through the symlink");
            }
        } else check(Arrays.equals(input, Files.readAllBytes(obstacle)), "blocking user input changed");
        check(Arrays.equals(source, Files.readAllBytes(original)), "source changed on cache failure");
        check(Arrays.equals(choices, Files.readAllBytes(disabled)), "cache failure changed user choices");
        restored();
        if (!test.equals("sapd_cache_denied")) Files.delete(obstacle);
        if (test.equals("sapd_cache_bad_original")) Files.write(original, originalBytes);
        enable();
        check(jobs().containsKey(SAPD), "repaired cache did not re-register sapd");
        check(Files.isDirectory(directory), "asset cache was not prepared");
        try (java.util.stream.Stream<Path> paths = Files.list(directory)) {
            check(paths.count() == 0, "asset cache probe was not removed");
        }
        restored();
    }

    private void sapdCacheInputs() throws IOException {
        Path directory = sapdCache();
        Files.createDirectories(directory);
        byte[] input = "synthetic partial runtime input, not an Apple asset".getBytes(StandardCharsets.US_ASCII);
        Path file = directory.resolve("CommerceKit");
        Files.write(file, input);
        enable();
        check(jobs().containsKey(SAPD), "partial inputs incorrectly prevented request-triggered preparation");
        check(Arrays.equals(input, Files.readAllBytes(file)), "startup changed runtime input");
        try (java.util.stream.Stream<Path> paths = Files.list(directory)) {
            check(paths.count() == 1, "startup created runtime assets or retained a probe");
        }
        restored();
    }

    private void run(String test) throws IOException {
        switch (test) {
            case "codec": codec(); break;
            case "truncation":
                for (int n = 0; n < 40; n++) {
                    try {
                        AppleServicesEnabler.Bplist.read(new byte[n]);
                        throw new AssertionError("short plist accepted: " + n);
                    } catch (IOException expected) { /* required public failure */ }
                }
                break;
            case "restore":
            case "old_stamp": {
                byte[] backup = Files.readAllBytes(original);
                enable();
                restored();
                check(Files.exists(stamp), "successful migration has no stamp");
                check(Arrays.equals(backup, Files.readAllBytes(original)), "original was rewritten");
                break;
            }
            case "missing_original":
            case "missing_cache":
            case "bad_original":
            case "bad_cache": unchangedOnSourceError(); break;
            case "repeat": repeat(); break;
            case "post_stamp_disable": {
                enable();
                Map<Object, Object> overrides = dict(read(disabled));
                overrides.put(LABEL, Boolean.TRUE);
                byte[] choice = AppleServicesEnabler.Bplist.write(overrides);
                Files.write(disabled, choice);
                enable();
                check(Arrays.equals(choice, Files.readAllBytes(disabled)),
                        "unchanged boot cleared a new explicit override");
                break;
            }
            case "reprune_after_stamp":
                enable();
                Files.copy(root.resolve("pruned.bplist"), cache, java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                enable();
                restored();
                break;
            case "missing_sapd": enable(); noSapd(); break;
            case "removed_sapd":
                enable();
                check(jobs().containsKey(SAPD), "present sapd fixture was not registered");
                Files.delete(root.resolve("usr/libexec/sapd-ios"));
                enable();
                noSapd();
                break;
            case "present_sapd": {
                enable();
                Map<Object, Object> job = dict(jobs().get(SAPD));
                check(Arrays.asList("/usr/libexec/sapd-ios", "serve").equals(job.get("ProgramArguments")),
                        "sapd arguments changed");
                check(Boolean.TRUE.equals(job.get("RunAtLoad")) && Boolean.TRUE.equals(job.get("KeepAlive")),
                        "present sapd lifecycle changed");
                check(Long.valueOf(15).equals(job.get("ThrottleInterval")), "sapd throttle changed");
                check("/private/var/tmp/sapd.log".equals(job.get("StandardOutPath"))
                        && "/private/var/tmp/sapd.log".equals(job.get("StandardErrorPath")),
                        "sapd log paths changed");
                Map<Object, Object> env = dict(job.get("EnvironmentVariables"));
                check("/private/var/tmp/sapd-home".equals(env.get("SAPD_HOME"))
                        && "/private/var/tmp/sapd-home".equals(env.get("HOME")),
                        "sapd environment changed");
                break;
            }
            case "stale_sapd_missing_original":
            case "stale_sapd_bad_original":
            case "stale_sapd_unreadable_original": staleSapdWithoutOriginal(test); break;
            case "sapd_removed_during_write": sapdChangesDuringWrite(true); break;
            case "sapd_added_during_write": sapdChangesDuringWrite(false); break;
            case "sapd_home_file":
            case "sapd_home_symlink":
            case "sapd_home_parent_file": sapdHome(test); break;
            case "sapd_cache_file":
            case "sapd_cache_parent_file":
            case "sapd_cache_symlink":
            case "sapd_cache_denied":
            case "sapd_cache_stale":
            case "sapd_cache_bad_original": sapdCacheBlocked(test); break;
            case "sapd_cache_inputs": sapdCacheInputs(); break;
            case "explicit_binary":
            case "explicit_xml": explicitDisabled(); break;
            case "unowned_override":
                byte[] deny = Files.readAllBytes(disabled);
                enable();
                check(Arrays.equals(deny, Files.readAllBytes(disabled)), "Java claimed an unowned override");
                check(dict(read(disabled)).get("example.unrelated").equals(Boolean.TRUE),
                        "unrelated disable was cleared");
                restored();
                break;
            case "enable": enable(); break;
            case "malformed_reference":
            case "malformed_offset":
            case "malformed_count": malformed(test); break;
            default: throw new AssertionError("unknown test: " + test);
        }
    }

    public static void main(String[] args) throws IOException {
        check(args.length == 2, "usage: test-name disposable-root");
        if ("labels".equals(args[0])) {
            for (String label : new java.util.TreeSet<>(AppleServicesEnabler.ENABLE_LABELS)) {
                System.out.println(label);
            }
            return;
        }
        new AppleServicesEnablerTest(new File(args[1]).toPath()).run(args[0]);
        System.out.println("PASS " + args[0]);
    }
}
