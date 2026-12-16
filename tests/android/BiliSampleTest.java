// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;

/** Run after scripts/build-bili-sample.sh. All writes are to a fresh temporary phone home. */
public final class BiliSampleTest {
    private static final String LIB = "idroid-bili-next.dylib";
    private static final String OLD = "idroid-bili-sample.dylib";

    private static void check(Path home, String mode, String... options) {
        List<String> command = new ArrayList<>(Arrays.asList(options));
        List<String> expected = new ArrayList<>(command);
        HashMap<String, String> host = new HashMap<>();
        host.put(BiliSample.PROFILE, "inherited");
        host.put("DEVELOPER", "keep");
        BiliSample.configure(home.toFile(), command, host, true);
        String selection = host.get(BiliSample.PROFILE);
        if (mode == null ? selection != null
                : selection == null || !selection.matches(mode + " [0-9a-f]{64}"))
            throw new AssertionError("unexpected profile: " + selection);
        if (!"keep".equals(host.get("DEVELOPER"))) throw new AssertionError();
        BiliSample.configure(home.toFile(), command, host, false);
        if (host.containsKey(BiliSample.PROFILE)) throw new AssertionError("unsafe custom boot");
        if (!expected.equals(command)) throw new AssertionError(command + " expected " + expected);
    }

    public static void main(String[] args) throws Exception {
        Path out = Paths.get("build/guest-video");
        Path home = Files.createTempDirectory("video-profile-");
        Path dir = Files.createDirectories(home.resolve("root/usr/libexec"));
        Path lib = home.resolve(LIB), profile = home.resolve("bili-video.profile");
        byte[] sample = Files.readAllBytes(out.resolve("sample.profile"));
        byte[] software = Files.readAllBytes(out.resolve("sample-software.profile"));
        try {
            Files.write(profile, sample);
            check(home, null);  // profile alone
            Files.write(lib, new byte[] {1, 2, 3});
            check(home, null);  // stale or interrupted library copy
            Files.write(lib, Files.readAllBytes(out.resolve(LIB)));
            check(home, "sample", "--system-env", "CA_DISABLE_COMPUTE_BLUR=1");
            check(home, null, "--only", "Other");
            check(home, null, "--guest-env", "OTHER=1");
            check(home, null, "--system-env", "DYLD_INSERT_LIBRARIES=existing");
            check(home, null, "--system-env", "IDROID_BILI_VIDEO=sample-software");
            check(home, null, "--only", "bili-universal", "--guest-env", "IDROID_BILI_VIDEO=sample");
            check(home, null, "--only", "bili-universal", "--system-env", "DYLD_INSERT_LIBRARIES=custom");

            for (Path conflict : Arrays.asList(home.resolve("ikernel.run"),
                    home.resolve(".idroid-bili-sample.stage"), dir.resolve(OLD), dir.resolve(LIB))) {
                Files.createFile(conflict);
                check(home, null);
                Files.delete(conflict);
            }
            Files.write(profile, "software\n".getBytes(StandardCharsets.US_ASCII));
            check(home, null);
            Files.write(profile, software);
            check(home, "sample-software");
            Files.write(profile, sample);
            check(home, "sample");
            Files.delete(profile);
            check(home, null);  // rollback with the library still present
            System.out.println("BiliSampleTest passed");
        } finally {
            for (Path p : Arrays.asList(profile, lib, dir.resolve(OLD), dir.resolve(LIB), home.resolve("ikernel.run"),
                    home.resolve(".idroid-bili-sample.stage"), dir, dir.getParent(), home.resolve("root"), home))
                Files.deleteIfExists(p);
        }
    }
}
