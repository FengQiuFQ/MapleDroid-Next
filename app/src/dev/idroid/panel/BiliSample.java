// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.List;
import java.util.Map;

import static java.nio.file.LinkOption.NOFOLLOW_LINKS;

/** Optional phone playback comparison. Never writes the guest or its boot options. */
final class BiliSample {
    private static final String LIBRARY = "idroid-bili-next.dylib";
    static final String PROFILE = "IDROID_PANEL_BILI_PROFILE";

    private BiliSample() { }

    static void configure(File home, List<String> command, Map<String, String> host, boolean eligible) {
        host.remove(PROFILE);
        if (!eligible) return;
        Path dir = home.toPath();
        Path profile = dir.resolve("bili-video.profile");
        if (!Files.isRegularFile(profile, NOFOLLOW_LINKS)) return;
        // Keep developer launches and the upstream installer independent.
        if (command.contains("--only") || command.contains("--guest-env")
                || !Files.notExists(dir.resolve("ikernel.run"), NOFOLLOW_LINKS)
                || !Files.notExists(dir.resolve(".idroid-bili-sample.stage"), NOFOLLOW_LINKS)
                || !Files.notExists(dir.resolve("root/usr/libexec/idroid-bili-sample.dylib"), NOFOLLOW_LINKS)
                || !Files.notExists(dir.resolve("root/usr/libexec/" + LIBRARY), NOFOLLOW_LINKS))
            return;
        for (String option : command) {
            if (option.startsWith("DYLD_INSERT_LIBRARIES=") || option.startsWith("IDROID_BILI_VIDEO=")) return;
        }
        Path library = dir.resolve(LIBRARY);
        try {
            if (Files.size(profile) > 96 || !Files.isRegularFile(library, NOFOLLOW_LINKS)) return;
            long size = Files.size(library);
            if (size == 0 || size > 1024 * 1024) return;
            String spec = new String(Files.readAllBytes(profile), StandardCharsets.US_ASCII);
            String mode = spec.startsWith("sample-software ") ? "sample-software" : "sample";
            byte[] digest = MessageDigest.getInstance("SHA-256").digest(Files.readAllBytes(library));
            StringBuilder expected = new StringBuilder(mode).append(' ');
            for (byte b : digest) {
                expected.append(Character.forDigit((b >>> 4) & 15, 16));
                expected.append(Character.forDigit(b & 15, 16));
            }
            if (!spec.equals(expected.append('\n').toString())) return;
            // Host-only. No trace filter, guest environment slot or path from the profile.
            host.put(PROFILE, spec.substring(0, spec.length() - 1));
        } catch (IOException | NoSuchAlgorithmException ignored) {
            // A missing or incomplete comparison must not prevent normal startup.
        }
    }
}
