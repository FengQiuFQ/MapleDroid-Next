// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

/** Real pinned inputs, production downloader, full CLI archive and installer. */
public final class SileoPayloadTest {
    private SileoPayloadTest() { }
    private static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }
    public static void main(String[] args) throws Exception {
        File fwprep = new File(args[0]);
        File home = new File(args[1]);
        File root = new File(home, "root");
        SileoBootstrap.installOrRefresh(null, root, false);
        check(!root.exists(), "ordinary mode must not install or download a bootstrap");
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
            File file = new File(jb, relative);
            check(file.isFile() && file.length() > 0, "missing actual payload " + relative);
            System.out.println("installed payload " + relative + " " + file.length());
        }
        Path personal = new File(jb, "etc/apt/sources.list.d/user-test.sources").toPath();
        Files.createDirectories(personal.getParent());
        byte[] marker = "synthetic repository marker, no request\n".getBytes(StandardCharsets.UTF_8);
        Files.write(personal, marker);
        SileoBootstrap.installOrRefresh(null, root, true);
        check(java.util.Arrays.equals(marker, Files.readAllBytes(personal)), "refresh changed user source");
        SileoBootstrap.installOrRefresh(null, root, false);
        check(java.util.Arrays.equals(marker, Files.readAllBytes(personal)), "disabled refresh removed user data");
        System.out.println("real pinned rootless inputs and production installation passed");
    }
}
