// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.channels.FileChannel;
import java.nio.file.Files;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.PosixFilePermission;
import java.util.Arrays;
import java.util.EnumSet;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Unpacks APK bundle/asset subtrees into the guest filesystem with world-readable/executable
 * modes so non-root guest processes can traverse and read them under guest access(2) checks.
 */
final class BundleAssets {
    private BundleAssets() { }

    interface ModeSetter {
        void chmod(File f, int mode) throws IOException;
    }

    static int install(File privateDir, File archive, String prefix, File to, boolean executableFiles) throws IOException {
        return install(privateDir, archive, prefix, to, executableFiles, BundleAssets::setPosixMode);
    }

    /**
     * Copies every file entry under {@code prefix} from {@code archive} into {@code to},
     * returning the number of matching file entries.
     */
    static synchronized int install(File privateDir, File archive, String prefix, File to,
                                    boolean executableFiles, ModeSetter chmod) throws IOException {
        int files = 0;
        File root = to.getCanonicalFile();
        String rootPrefix = root.getPath() + File.separator;
        Set<File> verifiedDirs = new HashSet<>();
        Contents contents = new Contents();
        try (ZipFile apk = new ZipFile(archive); Staging staging = new Staging(privateDir)) {
            if (staging.file.exists()) staging.acquire();
            for (Enumeration<? extends ZipEntry> all = apk.entries(); all.hasMoreElements(); ) {
                ZipEntry e = all.nextElement();
                if (e.isDirectory() || !e.getName().startsWith(prefix)) continue;
                File f = new File(to, e.getName().substring(prefix.length()));
                if (!f.getCanonicalPath().startsWith(rootPrefix)) continue;
                files++;
                File parent = f.getParentFile();
                if (!parent.isDirectory() && !parent.mkdirs())
                    throw new IOException("cannot create bundle directory: " + parent);
                ensureDirModes(parent, to, verifiedDirs, chmod);
                if (f.exists() && f.length() == e.getSize() && contents.matches(apk, e, f)) {
                    chmod.chmod(f, contents.mode(executableFiles));
                    continue;
                }
                // A new file, not the old one written over: a process that has it mapped keeps its own.
                File fresh = staging.acquire();
                try {
                    try (InputStream in = apk.getInputStream(e);
                         OutputStream out = Files.newOutputStream(fresh.toPath(), StandardOpenOption.CREATE_NEW)) {
                        contents.copy(in, out, e.getSize());
                    }
                    chmod.chmod(fresh, contents.mode(executableFiles));
                    if (!fresh.renameTo(f)) throw new IOException("cannot put " + f + " in place");
                } catch (IOException | RuntimeException failure) {
                    try {
                        Files.deleteIfExists(fresh.toPath());
                    } catch (IOException cleanup) {
                        failure.addSuppressed(cleanup);
                    }
                    throw failure;
                }
            }
        }
        return files;
    }

    // One app-private slot on the same filesystem as the guest. A matching
    // install needs no new inode. Only writers and crash cleanup take the lock.
    private static final class Staging implements AutoCloseable {
        final File file;
        private FileChannel channel;

        Staging(File privateDir) {
            file = new File(privateDir, ".bundle-install.new");
        }

        File acquire() throws IOException {
            if (channel == null) {
                // install serializes threads. Across processes, lock a stable
                // inode, not the file we rename. Closing the channel releases it.
                File lock = new File(file.getParentFile(), ".bundle-install.lock");
                channel = FileChannel.open(lock.toPath(), StandardOpenOption.CREATE, StandardOpenOption.WRITE);
                channel.lock();
                Files.deleteIfExists(file.toPath());
            }
            return file;
        }

        @Override public void close() throws IOException {
            if (channel != null) channel.close();
        }
    }

    private static void ensureDirModes(File dir, File stopAt, Set<File> verifiedDirs, ModeSetter chmod)
            throws IOException {
        for (File cur = dir; cur != null; cur = cur.getParentFile()) {
            if (verifiedDirs.add(cur)) chmod.chmod(cur, 0755);
            if (cur.equals(stopAt)) break;
        }
    }

    private static void setPosixMode(File f, int mode) throws IOException {
        Set<PosixFilePermission> perms = EnumSet.of(
                PosixFilePermission.OWNER_READ,
                PosixFilePermission.OWNER_WRITE,
                PosixFilePermission.GROUP_READ,
                PosixFilePermission.OTHERS_READ);
        if ((mode & 0111) != 0) {
            perms.add(PosixFilePermission.OWNER_EXECUTE);
            perms.add(PosixFilePermission.GROUP_EXECUTE);
            perms.add(PosixFilePermission.OTHERS_EXECUTE);
        }
        Files.setPosixFilePermissions(f.toPath(), perms);
    }

    private static boolean isMachO(byte[] b) {
        int m = ((b[0] & 0xff) << 24) | ((b[1] & 0xff) << 16) | ((b[2] & 0xff) << 8) | (b[3] & 0xff);
        return m == 0xFEEDFACE || m == 0xCEFAEDFE || m == 0xFEEDFACF || m == 0xCFFAEDFE
                || m == 0xCAFEBABE || m == 0xBEBAFECA;
    }

    // One pair of buffers per archive walk, not whole arrays per entry. On a
    // same-size mismatch install reopens the ZIP entry to write the new file.
    static final class Contents {
        private byte[] asset, disk;
        private boolean machO;

        int mode(boolean executable) {
            return executable || machO ? 0755 : 0644;
        }

        // ZIP and file streams need not return the same number of bytes per read.
        private static int fill(InputStream in, byte[] buf) throws IOException {
            int n = 0;
            while (n < buf.length) {
                int count = in.read(buf, n, buf.length - n);
                if (count < 0) break;
                if (count == 0) {
                    int b = in.read();
                    if (b < 0) break;
                    buf[n++] = (byte) b;
                } else n += count;
            }
            return n;
        }

        private int readAsset(InputStream in, long offset, long size) throws IOException {
            if (asset == null) asset = new byte[32768];
            int n = fill(in, asset);
            if (offset == 0) machO = n >= 4 && isMachO(asset);
            if (n == 0 && size >= 0 && offset != size) throw new IOException("wrong bundle entry size");
            return n;
        }

        boolean matches(ZipFile apk, ZipEntry e, File file) throws IOException {
            try (InputStream in = apk.getInputStream(e); InputStream old = new FileInputStream(file)) {
                return matches(in, old, e.getSize());
            }
        }

        private boolean equalBlock(int n) {
            if (n == asset.length) return Arrays.equals(asset, disk);
            for (int i = 0; i < n; i++) if (asset[i] != disk[i]) return false;
            return true;
        }

        boolean matches(InputStream in, InputStream old, long size) throws IOException {
            boolean equal = true;
            long offset = 0;
            // Finish both streams even on mismatch: don't hide a later I/O error.
            for (;;) {
                int n = readAsset(in, offset, size);
                if (disk == null) disk = new byte[asset.length];
                int m = fill(old, disk);
                if (n == 0 && m == 0) return equal;
                if (equal && (n != m || !equalBlock(n))) equal = false;
                offset += n;
            }
        }

        void copy(InputStream in, OutputStream out, long size) throws IOException {
            long offset = 0;
            for (int n; (n = readAsset(in, offset, size)) > 0; offset += n) out.write(asset, 0, n);
        }
    }
}
