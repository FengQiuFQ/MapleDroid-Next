// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.attribute.PosixFilePermission;
import java.util.Arrays;
import java.util.Comparator;
import java.util.EnumSet;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

public final class BundleAssetsTest {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }

    private static final byte[] MACHO_64 = new byte[]{
            (byte) 0xcf, (byte) 0xfa, (byte) 0xed, (byte) 0xfe, 0, 0, 0, 0
    };

    private static void addEntry(ZipOutputStream zos, String name, byte[] data) throws IOException {
        zos.putNextEntry(new ZipEntry(name));
        zos.write(data);
        zos.closeEntry();
    }

    private static InputStream shortReads(byte[] data, int limit) {
        return new ByteArrayInputStream(data) {
            private boolean zero = true;

            @Override public int read(byte[] buf, int off, int len) {
                if (zero) {
                    zero = false;
                    return 0;
                }
                return super.read(buf, off, Math.min(limit, len));
            }
        };
    }

    private static void streamChecks() throws IOException {
        BundleAssets.Contents contents = new BundleAssets.Contents();
        for (int size : new int[]{4, 0, 1, 3, 32767, 32768, 32769, 65539}) {
            byte[] data = Arrays.copyOf(MACHO_64, size);
            int mode = size < 4 ? 0644 : 0755;
            check(contents.matches(shortReads(data, 3), shortReads(data, 7), size));
            check(contents.mode(false) == mode);
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            contents.copy(shortReads(data, 1), out, size);
            check(contents.mode(false) == mode && Arrays.equals(data, out.toByteArray()));
            byte[] other = Arrays.copyOf(data, size + 1);
            check(!contents.matches(shortReads(data, 7), shortReads(other, 2), size));
            check(!contents.matches(shortReads(other, 2), shortReads(data, 7), size + 1));
            if (size > 0) {
                data[size - 1] ^= 1;
                check(!contents.matches(shortReads(data, 3), new ByteArrayInputStream(other, 0, size), size));
            }
        }
        // Even an early mismatch must not hide a read failure at the other end.
        IOException failure = new IOException("late failure");
        InputStream old = new FilterInputStream(new ByteArrayInputStream(new byte[65536])) {
            @Override public int read(byte[] buf, int off, int len) throws IOException {
                int n = super.read(buf, off, len);
                if (n < 0) throw failure;
                return n;
            }
        };
        try {
            contents.matches(new ByteArrayInputStream(Arrays.copyOf(MACHO_64, 65536)), old, 65536);
            throw new AssertionError();
        } catch (IOException expected) {
            check(expected == failure);
        }
        try {
            contents.copy(shortReads(MACHO_64, 2), new ByteArrayOutputStream(), MACHO_64.length + 1);
            throw new AssertionError();
        } catch (IOException expected) { /* short ZIP entry */ }
    }

    private static void replaceChecks(Path tmp) throws IOException {
        File apk = tmp.resolve("update.apk").toFile();
        File dir = tmp.resolve("update").toFile();
        Path bin = dir.toPath().resolve("binary");
        byte[] data = Arrays.copyOf(MACHO_64, 65537);
        try (ZipOutputStream zip = new ZipOutputStream(new FileOutputStream(apk))) {
            addEntry(zip, "assets/gpu/binary", data);
        }
        check(BundleAssets.install(tmp.toFile(), apk, "assets/gpu/", dir, false) == 1);
        // First verification after upgrade can have no space for a new
        // lock inode. Make opening one fail even when the test runs as root.
        Path blocked = Files.createDirectory(tmp.resolve("no-lock"));
        Files.createDirectory(blocked.resolve(".bundle-install.lock"));
        check(BundleAssets.install(blocked.toFile(), apk, "assets/gpu/", dir, false) == 1);
        check(BundleAssets.install(blocked.toFile(), apk, "assets/missing/", dir, false) == 0);
        // A killed writer left a full slot. Even when the target already
        // matches, reclaim just the private slot, never arbitrary guest files.
        Path staged = tmp.resolve(".bundle-install.new");
        Path unrelated = Files.write(dir.toPath().resolve(".bundle-123.new"), MACHO_64);
        Files.write(staged, data);
        BundleAssets.install(tmp.toFile(), apk, "assets/gpu/", dir, false);
        check(!Files.exists(staged) && Arrays.equals(MACHO_64, Files.readAllBytes(unrelated)));
        Files.delete(unrelated);
        Path previous = Files.createLink(tmp.resolve("previous"), bin);
        chmod(bin.toFile(), EnumSet.of(PosixFilePermission.OWNER_READ, PosixFilePermission.OWNER_WRITE));
        BundleAssets.install(tmp.toFile(), apk, "assets/gpu/", dir, false);
        check(Files.isSameFile(bin, previous) && perms(bin.toFile()).contains(PosixFilePermission.OTHERS_EXECUTE));
        byte[] stale = data.clone();
        stale[stale.length - 1] ^= 1;
        Files.write(bin, stale);

        // The sole entry inflates normally but its central directory promises one
        // extra byte. The size check fails only after all 65537 bytes were staged.
        ByteBuffer bad = ByteBuffer.wrap(Files.readAllBytes(apk.toPath())).order(ByteOrder.LITTLE_ENDIAN);
        int central = bad.getInt(bad.capacity() - ZipEntry.ENDHDR + ZipEntry.ENDOFF);
        bad.putInt(central + ZipEntry.CENLEN, data.length + 1);
        File broken = Files.write(tmp.resolve("short.apk"), bad.array()).toFile();
        try {
            BundleAssets.install(tmp.toFile(), broken, "assets/gpu/", dir, false);
            throw new AssertionError();
        } catch (IOException expected) {
            check("wrong bundle entry size".equals(expected.getMessage()));
            check(Files.isSameFile(bin, previous) && Arrays.equals(stale, Files.readAllBytes(bin)));
            check(!Files.exists(staged) && Arrays.equals(dir.list(), new String[]{"binary"}));
        }

        try {
            BundleAssets.install(tmp.toFile(), apk, "assets/gpu/", dir, false, (f, mode) -> {
                if (f.isFile()) throw new IOException("chmod");
            });
            throw new AssertionError();
        } catch (IOException expected) {
            check("chmod".equals(expected.getMessage()) && Arrays.equals(stale, Files.readAllBytes(bin)));
            check(!Files.exists(staged) && Arrays.equals(dir.list(), new String[]{"binary"}));
        }
        BundleAssets.install(tmp.toFile(), apk, "assets/gpu/", dir, false);
        check(!Files.isSameFile(bin, previous) && Arrays.equals(stale, Files.readAllBytes(previous)));
        check(Arrays.equals(data, Files.readAllBytes(bin)) && perms(bin.toFile()).contains(PosixFilePermission.OTHERS_EXECUTE));
    }

    private static void blockChecks(Path tmp) throws IOException {
        // Empty and multi-read entries; a difference in only the last byte still needs replacement.
        byte[] payload = new byte[65537];
        new java.util.Random(75).nextBytes(payload);
        File apk = tmp.resolve("blocks.apk").toFile();
        File blocks = tmp.resolve("blocks").toFile();
        try (ZipOutputStream zos = new ZipOutputStream(new FileOutputStream(apk))) {
            ZipEntry empty = new ZipEntry("assets/test/empty");
            empty.setMethod(ZipEntry.STORED);
            empty.setSize(0);
            empty.setCrc(0);
            zos.putNextEntry(empty);
            zos.closeEntry();
            addEntry(zos, "assets/test/data", payload);
        }
        check(BundleAssets.install(tmp.toFile(), apk, "assets/test/", blocks, false) == 2);
        check(Files.size(blocks.toPath().resolve("empty")) == 0);
        Path data = blocks.toPath().resolve("data");
        byte[] changed = Files.readAllBytes(data);
        check(Arrays.equals(payload, changed));
        changed[changed.length - 1] ^= 1;
        Files.write(data, changed);
        check(BundleAssets.install(tmp.toFile(), apk, "assets/test/", blocks, false) == 2);
        check(Arrays.equals(payload, Files.readAllBytes(data)));
    }

    private static void stampChecks(Path tmp) throws IOException {
        File apk = tmp.resolve("stable.apk").toFile();
        File dir = tmp.resolve("stable").toFile();
        File dest = tmp.resolve("graphics").toFile();
        String prefix = "assets/graphics/";
        byte[] text = "v1".getBytes(StandardCharsets.UTF_8);
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(apk))) {
            addEntry(out, prefix + "Info", text);
            addEntry(out, prefix + "MacOS/bin", MACHO_64);
        }
        Files.createDirectory(dir.toPath());
        File info = new File(dest, "Info");
        File bin = new File(dest, "MacOS/bin");
        File stamp = BundleAssets.stampFile(dir, prefix, dest);
        BundleAssets.ModeSetter set = BundleAssets::setPosixMode;
        check(BundleAssets.install(dir, apk, prefix, dest, false, set) == 2 && !stamp.exists());
        check(BundleAssets.install(dir, apk, "assets/missing/", dest, false, set, "a") == 0);
        check(!BundleAssets.stampFile(dir, "assets/missing/", dest).exists());
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "a") == 2);
        check(stamp.isFile());
        byte[] original = Files.readAllBytes(apk.toPath());
        long time = apk.lastModified();
        Path lock = dir.toPath().resolve(".bundle-install.lock");
        Files.delete(lock);
        Files.createDirectory(lock);
        // Hold the synthetic package identity fixed and make opening the ZIP fail.
        // A hit still verifies the targets and repairs permissions without a writer lock.
        Files.write(apk.toPath(), new byte[original.length]);
        check(apk.setLastModified(time));
        chmod(bin.getParentFile(), EnumSet.of(PosixFilePermission.OWNER_READ, PosixFilePermission.OWNER_WRITE,
                PosixFilePermission.OWNER_EXECUTE));
        chmod(bin, EnumSet.of(PosixFilePermission.OWNER_READ, PosixFilePermission.OWNER_WRITE));
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "a") == 2);
        check(perms(bin.getParentFile()).contains(PosixFilePermission.OTHERS_EXECUTE));
        check(perms(bin).contains(PosixFilePermission.OTHERS_EXECUTE));
        check(!perms(info).contains(PosixFilePermission.OTHERS_EXECUTE));
        try {
            BundleAssets.install(dir, apk, prefix, dest, false, (f, m) -> {
                if (f.equals(info)) throw new IOException("mode");
            }, "a");
            throw new AssertionError();
        } catch (IOException expected) {
            check("mode".equals(expected.getMessage()));
        }
        for (String id : new String[]{"b", null}) {
            try {
                BundleAssets.install(dir, apk, prefix, dest, false, set, id);
                throw new AssertionError();
            } catch (java.util.zip.ZipException expected) { /* changed or unavailable identity */ }
        }
        Files.write(apk.toPath(), original);
        check(apk.setLastModified(time));
        Files.delete(lock);
        Path slot = Files.write(dir.toPath().resolve(".bundle-install.new"), text);
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "a") == 2 && !Files.exists(slot));

        // A guest can keep both size and mtime. Do not trust those for executables.
        long modified = bin.lastModified();
        byte[] stale = MACHO_64.clone();
        stale[stale.length - 1] ^= 1;
        Files.write(bin.toPath(), stale);
        check(bin.setLastModified(modified));
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "a") == 2);
        check(Arrays.equals(MACHO_64, Files.readAllBytes(bin.toPath())));
        byte[] valid = Files.readAllBytes(stamp.toPath());
        Files.write(stamp.toPath(), Arrays.copyOf(valid, valid.length / 2));
        Files.delete(info.toPath());
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "a") == 2 && info.isFile());
        check(Arrays.equals(valid, Files.readAllBytes(stamp.toPath())));
        byte[] bad = valid.clone();
        bad[bad.length - 2] ^= 1;
        Files.write(stamp.toPath(), bad);
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "a") == 2);
        check(Arrays.equals(valid, Files.readAllBytes(stamp.toPath())));

        // An escaping link must invalidate a hit and never yield a partial stamp.
        Path outside = Files.write(tmp.resolve("outside"), text);
        Files.delete(info.toPath());
        Files.createSymbolicLink(info.toPath(), outside);
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "a") == 1 && !stamp.exists());
        Files.delete(info.toPath());
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "a") == 2 && info.isFile());

        // Upgrade and rollback at the same path, size and mtime.
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(apk))) {
            addEntry(out, prefix + "Info", "v2".getBytes(StandardCharsets.UTF_8));
            addEntry(out, prefix + "MacOS/bin", MACHO_64);
        }
        check(apk.length() == original.length && apk.setLastModified(time));
        // Fail after the first replacement. Never publish a partial upgrade;
        // returning to the previous APK must also repair the modified first file.
        try {
            BundleAssets.install(dir, apk, prefix, dest, false, (f, m) -> {
                if (f.equals(bin)) throw new IOException("interrupted");
                set.chmod(f, m);
            }, "b");
            throw new AssertionError();
        } catch (IOException expected) {
            check("interrupted".equals(expected.getMessage()));
        }
        check(Arrays.equals(valid, Files.readAllBytes(stamp.toPath())));
        check(Files.readAllBytes(info.toPath())[1] == '2');
        byte[] upgraded = Files.readAllBytes(apk.toPath());
        Files.write(apk.toPath(), original);
        check(apk.setLastModified(time));
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "a") == 2);
        check(Arrays.equals(text, Files.readAllBytes(info.toPath())));
        Files.write(apk.toPath(), upgraded);
        check(apk.setLastModified(time));
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "b") == 2);
        check(Files.readAllBytes(info.toPath())[1] == '2');
        Files.write(apk.toPath(), original);
        check(apk.setLastModified(time));
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "c") == 2);
        check(Arrays.equals(text, Files.readAllBytes(info.toPath())));
        check(BundleAssets.install(dir, apk, prefix, dest, true, set, "c") == 2);
        check(perms(info).contains(PosixFilePermission.OTHERS_EXECUTE));
        Files.delete(stamp.toPath());
        Files.createDirectory(stamp.toPath()); // stamp publication fails; installing must still succeed
        check(BundleAssets.install(dir, apk, prefix, dest, false, set, "c") == 2);
        check(!perms(info).contains(PosixFilePermission.OTHERS_EXECUTE));
    }

    private static Set<PosixFilePermission> perms(File f) throws IOException {
        return Files.getPosixFilePermissions(f.toPath());
    }

    private static void chmod(File f, Set<PosixFilePermission> mode) throws IOException {
        Files.setPosixFilePermissions(f.toPath(), mode);
    }

    private static void deleteTree(Path root) throws IOException {
        if (!Files.exists(root)) return;
        Files.walk(root).sorted(Comparator.reverseOrder()).forEach(p -> {
            try { Files.deleteIfExists(p); } catch (IOException ignored) { }
        });
    }

    public static void main(String[] args) throws Exception {
        Path tmp = Files.createTempDirectory("bundle-assets-test");
        try {
            File apk = tmp.resolve("test.apk").toFile();
            byte[] plist = "<plist/>".getBytes(StandardCharsets.UTF_8);
            byte[] script = "#!/bin/sh\n".getBytes(StandardCharsets.UTF_8);

            try (ZipOutputStream zos = new ZipOutputStream(new FileOutputStream(apk))) {
                addEntry(zos, "assets/reims-graphics.bundle/Info.plist", plist);
                addEntry(zos, "assets/reims-graphics.bundle/reims-graphics", MACHO_64);
                addEntry(zos, "assets/reims-graphics.bundle/../../escape.txt", plist);
                addEntry(zos, "assets/reims-graphics-macos.bundle/Contents/Info.plist", plist);
                addEntry(zos, "assets/reims-graphics-macos.bundle/Contents/MacOS/reims-graphics", MACHO_64);
                addEntry(zos, "assets/clip/Clip.app/Clip", script);
            }

            // 1. Fresh iOS bundle install: dirs 0755-accessible, plist readable, Mach-O readable+exec.
            File iosBundle = tmp.resolve("ios/System/Library/Extensions/reims-graphics.bundle").toFile();
            check(BundleAssets.install(tmp.toFile(), apk, "assets/reims-graphics.bundle/", iosBundle, false) == 2);
            check(!tmp.resolve("ios/System/Library/escape.txt").toFile().exists());
            check(perms(iosBundle).contains(PosixFilePermission.OTHERS_READ));
            check(perms(iosBundle).contains(PosixFilePermission.OTHERS_EXECUTE));
            File iosPlist = new File(iosBundle, "Info.plist");
            File iosBin = new File(iosBundle, "reims-graphics");
            check(perms(iosPlist).contains(PosixFilePermission.OTHERS_READ));
            check(!perms(iosPlist).contains(PosixFilePermission.OTHERS_EXECUTE));
            check(perms(iosBin).contains(PosixFilePermission.OTHERS_READ));
            check(perms(iosBin).contains(PosixFilePermission.OTHERS_EXECUTE));

            // 2. Upgrade repair from Android 0700/0600 with identical file bytes.
            Set<PosixFilePermission> dir0700 = EnumSet.of(
                    PosixFilePermission.OWNER_READ, PosixFilePermission.OWNER_WRITE, PosixFilePermission.OWNER_EXECUTE);
            Set<PosixFilePermission> file0600 = EnumSet.of(
                    PosixFilePermission.OWNER_READ, PosixFilePermission.OWNER_WRITE);
            chmod(iosPlist, file0600);
            chmod(iosBin, file0600);
            chmod(iosBundle, dir0700);
            check(BundleAssets.install(tmp.toFile(), apk, "assets/reims-graphics.bundle/", iosBundle, false) == 2);
            check(perms(iosBundle).contains(PosixFilePermission.OTHERS_READ));
            check(perms(iosBundle).contains(PosixFilePermission.OTHERS_EXECUTE));
            check(perms(iosPlist).contains(PosixFilePermission.OTHERS_READ));
            check(perms(iosBin).contains(PosixFilePermission.OTHERS_READ));
            check(perms(iosBin).contains(PosixFilePermission.OTHERS_EXECUTE));

            // 3. macOS bundle layout with nested Contents/MacOS directory.
            File macBundle = tmp.resolve("mac/System/Library/Extensions/reims-graphics.bundle").toFile();
            check(BundleAssets.install(tmp.toFile(), apk, "assets/reims-graphics-macos.bundle/", macBundle, false) == 2);
            File macMacOS = new File(macBundle, "Contents/MacOS");
            File macBin = new File(macMacOS, "reims-graphics");
            check(perms(macBundle).contains(PosixFilePermission.OTHERS_EXECUTE));
            check(perms(macMacOS).contains(PosixFilePermission.OTHERS_READ));
            check(perms(macMacOS).contains(PosixFilePermission.OTHERS_EXECUTE));
            check(perms(macBin).contains(PosixFilePermission.OTHERS_READ));
            check(perms(macBin).contains(PosixFilePermission.OTHERS_EXECUTE));

            // 4. Executable asset copy (GuestFiles.copy semantics).
            File clipDir = tmp.resolve("clip").toFile();
            check(BundleAssets.install(tmp.toFile(), apk, "assets/clip/", clipDir, true) == 1);
            File clipBin = new File(clipDir, "Clip.app/Clip");
            check(perms(clipBin).contains(PosixFilePermission.OTHERS_READ));
            check(perms(clipBin).contains(PosixFilePermission.OTHERS_EXECUTE));

            // 5. Missing prefix returns 0 without creating target.
            File missing = tmp.resolve("missing/bundle").toFile();
            check(BundleAssets.install(tmp.toFile(), apk, "assets/does-not-exist/", missing, false) == 0);
            check(!missing.exists());

            streamChecks();
            replaceChecks(tmp);
            blockChecks(tmp);
            stampChecks(tmp);
            System.out.println("BundleAssetsTest passed: fresh, permissions, macOS, clip, traversal, short reads, atomic replacement, stamps, rollback");
        } finally {
            deleteTree(tmp);
        }
    }
}
