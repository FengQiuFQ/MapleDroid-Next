// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayDeque;
import java.util.Deque;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

/** Real pinned inputs, production downloader, full CLI archive and installer. */
public final class SileoPayloadTest {
    private SileoPayloadTest() { }
    private static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }
    // Guest absolute links must resolve inside the fixture, never on the runner.
    private static Path guestFile(Path root, String name) throws Exception {
        root = root.toAbsolutePath().normalize();
        Path current = root;
        Deque<String> remaining = new ArrayDeque<>();
        for (String part : name.split("/")) remaining.addLast(part);
        int links = 0;
        while (!remaining.isEmpty()) {
            String part = remaining.removeFirst();
            if (part.isEmpty() || part.equals(".")) continue;
            if (part.equals("..")) {
                check(!current.equals(root), "payload link leaves the guest root");
                current = current.getParent();
                continue;
            }
            Path next = current.resolve(part);
            if (Files.isSymbolicLink(next)) {
                check(++links <= 40, "payload symlink loop");
                Path target = Files.readSymbolicLink(next);
                System.out.println("guest link /" + root.relativize(next) + " -> " + target);
                if (target.isAbsolute()) current = root;
                String[] parts = target.toString().split("/");
                for (int i = parts.length - 1; i >= 0; i--) remaining.addFirst(parts[i]);
            } else {
                current = next;
            }
        }
        return current;
    }
    public static void main(String[] args) throws Exception {
        File fwprep = new File(args[0]);
        File home = new File(args[1]);
        File root = new File(home, "root");
        boolean firmware = args.length == 3 && args[2].equals("--installed-firmware");
        if (firmware) {
            check(new File(root, "sbin/launchd").isFile(), "installed guest firmware is required");
        } else {
            SileoBootstrap.installOrRefresh(null, root, false);
            check(!root.exists(), "ordinary mode must not install or download a bootstrap");
            Files.createDirectories(new File(root, "private/var").toPath());
            Files.createSymbolicLink(new File(root, "var").toPath(), Paths.get("private/var"));
        }
        List<SileoDownload.Item> items = SileoDownload.items(fwprep);
        File downloads = SileoDownload.dir(home);
        SileoDownload.fetch(items, downloads, SileoDownload.https("MapleDroid-Next-rootless-QA"),
                (done, total) -> { }, new AtomicBoolean());
        check(SileoDownload.ready(downloads), "verified downloads did not publish readiness");
        for (SileoDownload.Item item : items)
            System.out.println("verified input " + item.name + " " + item.size + " " + item.sha256);
        SileoBootstrap.installOrRefresh(SileoDownload.archive(fwprep, downloads), root, true);
        check(SileoBootstrap.isInstalled(root), "real bootstrap did not complete installation");
        File jb = new File(root, "private/var/jb");
        for (String relative : new String[]{"bin/sh", "usr/bin/dpkg", "usr/bin/apt", "usr/bin/apt-get",
                "Applications/Sileo.app/Sileo", "Library/dpkg/status"}) {
            Path file = guestFile(root.toPath(), "/var/jb/" + relative);
            check(Files.isRegularFile(file, LinkOption.NOFOLLOW_LINKS) && Files.size(file) > 0,
                    "missing actual payload " + relative + " at " + root.toPath().relativize(file));
            System.out.println("installed payload " + relative + " " + Files.size(file));
        }
        Path shell = guestFile(root.toPath(), "/var/jb/bin/sh");
        check(Files.isSameFile(shell, guestFile(root.toPath(), "/bin/sh")),
                "package /bin/sh interpreter does not reach the installed shell");
        Path personal = new File(jb, "etc/apt/sources.list.d/user-test.sources").toPath();
        Files.createDirectories(personal.getParent());
        byte[] marker = "synthetic repository marker, no request\n".getBytes(StandardCharsets.UTF_8);
        Files.write(personal, marker);
        SileoBootstrap.installOrRefresh(null, root, true);
        check(java.util.Arrays.equals(marker, Files.readAllBytes(personal)), "refresh changed user source");
        SileoBootstrap.installOrRefresh(null, root, false);
        check(java.util.Arrays.equals(marker, Files.readAllBytes(personal)), "disabled refresh removed user data");
        Files.delete(personal);
        System.out.println("real pinned rootless inputs and production installation passed");
    }
}
