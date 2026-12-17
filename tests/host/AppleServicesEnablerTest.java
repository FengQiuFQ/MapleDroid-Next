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
