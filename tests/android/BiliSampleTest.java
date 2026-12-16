// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/** Run after scripts/build-bili-sample.sh. All writes are to a fresh temporary phone home. */
public final class BiliSampleTest {
    private static final String LIB = "idroid-bili-next.dylib";
    private static final String OLD = "idroid-bili-sample.dylib";

    private static void check(Path home, String mode, String... options) {
        List<String> command = new ArrayList<>(Arrays.asList(options));
        List<String> expected = new ArrayList<>(command);
        if (mode != null) Collections.addAll(expected, "--only", "bili-universal",
                "--guest-env", "IDROID_BILI_VIDEO=" + mode,
                "--guest-env", "DYLD_INSERT_LIBRARIES=/usr/libexec/" + LIB);
        BiliSample.append(home.toFile(), command);
        if (!expected.equals(command)) throw new AssertionError(command + " expected " + expected);
    }

    public static void main(String[] args) throws Exception {
        Path out = Paths.get("build/guest-video");
        Path home = Files.createTempDirectory("video-profile-");
        Path dir = Files.createDirectories(home.resolve("root/usr/libexec"));
        Path lib = dir.resolve(LIB), profile = home.resolve("bili-video.profile");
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
            List<String> env = new ArrayList<>();
            for (int i = 0; i < 14; ++i) Collections.addAll(env, "--system-env", "X" + i + "=1");
            check(home, "sample", env.toArray(new String[0]));
            Collections.addAll(env, "--system-env", "LAST=1");
            check(home, null, env.toArray(new String[0]));

            for (Path conflict : Arrays.asList(home.resolve("ikernel.run"),
                    home.resolve(".idroid-bili-sample.stage"), dir.resolve(OLD))) {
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
            for (Path p : Arrays.asList(profile, lib, dir.resolve(OLD), home.resolve("ikernel.run"),
                    home.resolve(".idroid-bili-sample.stage"), dir, dir.getParent(), home.resolve("root"), home))
                Files.deleteIfExists(p);
        }
    }
}
