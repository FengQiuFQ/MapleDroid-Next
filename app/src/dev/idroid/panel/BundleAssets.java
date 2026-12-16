// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.PosixFilePermission;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;
import java.util.EnumSet;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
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
    static int install(File privateDir, File archive, String prefix, File to,
                       boolean executableFiles, ModeSetter chmod) throws IOException {
        return install(privateDir, archive, prefix, to, executableFiles, chmod, null);
    }

    // Only stable boot destinations of the system-installed APK supply an archive identity.
    static synchronized int install(File privateDir, File archive, String prefix, File to,
                                    boolean executableFiles, ModeSetter chmod, String apkId) throws IOException {
        File root = to.getCanonicalFile();
        Contents contents = new Contents();
        Set<File> verifiedDirs = new HashSet<>();
        try (Staging staging = new Staging(privateDir)) {
            if (staging.file.exists()) staging.acquire();
            Stamp stamp = null;
            if (apkId != null) {
                try {
                    stamp = new Stamp(privateDir, archive, apkId, prefix, root, executableFiles);
                } catch (IOException ignored) { /* Optional fingerprint. Use the ZIP instead. */ }
            }
            if (stamp != null) {
                contents.digest = sha256();
                Map<File, Integer> hit = stamp.verify(to, root, contents, executableFiles);
                if (hit != null) {
                    for (Map.Entry<File, Integer> entry : hit.entrySet()) {
                        ensureDirModes(entry.getKey().getParentFile(), to, verifiedDirs, chmod);
                        chmod.chmod(entry.getKey(), entry.getValue());
                    }
                    return hit.size();
                }
            }
            int files = 0;
            String rootPrefix = root.getPath() + File.separator;
            try (ZipFile apk = new ZipFile(archive)) {
                for (Enumeration<? extends ZipEntry> all = apk.entries(); all.hasMoreElements(); ) {
                    ZipEntry e = all.nextElement();
                    if (e.isDirectory() || !e.getName().startsWith(prefix)) continue;
                    String rel = e.getName().substring(prefix.length());
                    File f = new File(to, rel);
                    // File can cache canonical names across a guest replacing a file with a link.
                    String path = f.exists() ? f.toPath().toRealPath().toString() : f.getCanonicalPath();
                    if (!path.startsWith(rootPrefix)) {
                        if (stamp != null) stamp.complete = false;
                        continue;
                    }
                    files++;
                    File parent = f.getParentFile();
                    if (!parent.isDirectory() && !parent.mkdirs())
                        throw new IOException("cannot create bundle directory: " + parent);
                    ensureDirModes(parent, to, verifiedDirs, chmod);
                    if (f.exists() && f.length() == e.getSize() && contents.matches(apk, e, f)) {
                        chmod.chmod(f, contents.mode(executableFiles));
                    } else {
                        staging.replace(apk, e, f, contents, executableFiles, chmod);
                    }
                    if (stamp != null) stamp.add(rel, e.getSize(), contents);
                }
            }
            if (stamp != null) stamp.publish(files);
            return files;
        }
    }

    private static MessageDigest sha256() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new AssertionError(e);
        }
    }

    private static String hex(byte[] digest) {
        StringBuilder s = new StringBuilder(digest.length * 2);
        for (byte b : digest) {
            s.append(Character.forDigit((b >>> 4) & 0xf, 16));
            s.append(Character.forDigit(b & 0xf, 16));
        }
        return s.toString();
    }

    private static String hash(String text) {
        return hex(sha256().digest(text.getBytes(StandardCharsets.UTF_8)));
    }

    static File stampFile(File privateDir, String prefix, File to) throws IOException {
        return new File(new File(privateDir, "bundle-stamps"), hash(prefix + "\0" + to.getCanonicalPath()) + ".stamp");
    }

    // Skip the APK walk and inflation, not verification of guest-writable files.
    // Record digests of the ZIP bytes, never of a possibly changed destination.
    private static final class Stamp {
        final File file;
        final String header;
        final StringBuilder entries = new StringBuilder();
        boolean complete = true;

        Stamp(File dir, File apk, String id, String prefix, File root, boolean executable) throws IOException {
            file = stampFile(dir, prefix, root);
            header = "next1\t" + apk.getCanonicalPath() + "\t" + apk.length() + "\t" + apk.lastModified()
                    + "\t" + id + "\t" + prefix + "\t" + root + "\t" + executable + "\t";
        }

        void add(String rel, long length, Contents contents) {
            if (rel.indexOf('\t') >= 0 || rel.indexOf('\n') >= 0 || rel.indexOf('\r') >= 0) complete = false;
            if (complete) entries.append(length).append('\t').append(hex(contents.digest.digest()))
                    .append('\t').append(rel).append('\n');
        }

        Map<File, Integer> verify(File to, File root, Contents contents, boolean executable) {
            if (!file.isFile() || file.length() > (1 << 20)) return null;
            try {
                List<String> lines = Files.readAllLines(file.toPath(), StandardCharsets.UTF_8);
                int count = lines.size() - 2;
                if (count <= 0 || !lines.get(0).equals(header + count)) return null;
                StringBuilder body = new StringBuilder();
                for (int i = 0; i <= count; i++) body.append(lines.get(i)).append('\n');
                if (!lines.get(count + 1).equals("sha256\t" + hash(body.toString()))) return null;
                Map<File, Integer> modes = new LinkedHashMap<>();
                for (int i = 1; i <= count; i++) {
                    String[] fields = lines.get(i).split("\t", 3);
                    if (fields.length != 3 || fields[2].isEmpty()) return null;
                    File f = new File(to, fields[2]);
                    if (!f.isFile() || !f.toPath().toRealPath().equals(new File(root, fields[2]).toPath())
                            || !fields[0].equals(Long.toString(f.length()))) return null;
                    if (!fields[1].equals(contents.fingerprint(f))) return null;
                    if (modes.put(f, contents.mode(executable)) != null) return null;
                }
                return modes;
            } catch (IOException e) {
                return null; // Retry via the original ZIP and file comparison.
            }
        }

        void publish(int count) {
            if (!complete || count == 0) {
                file.delete();
                return;
            }
            File dir = file.getParentFile();
            if (!dir.isDirectory() && !dir.mkdirs()) return;
            String body = header + count + "\n" + entries;
            File fresh = null;
            try {
                fresh = File.createTempFile("stamp-", ".new", dir);
                Files.write(fresh.toPath(), (body + "sha256\t" + hash(body) + "\n").getBytes(StandardCharsets.UTF_8));
                Files.move(fresh.toPath(), file.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            } catch (IOException e) {
                // Optional cache. The guest files were already installed successfully.
                if (fresh != null) fresh.delete();
            }
        }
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

        // A new file, not the old one written over: a process that has it mapped keeps its own.
        void replace(ZipFile apk, ZipEntry e, File f, Contents contents, boolean executableFiles, ModeSetter chmod)
                throws IOException {
            File fresh = acquire();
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

    static void setPosixMode(File f, int mode) throws IOException {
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
        private MessageDigest digest;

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
            if (digest != null) {
                if (offset == 0) digest.reset();
                digest.update(asset, 0, n);
            }
            if (n == 0 && size >= 0 && offset != size) throw new IOException("wrong bundle entry size");
            return n;
        }

        private String fingerprint(File f) throws IOException {
            try (InputStream in = new FileInputStream(f)) {
                long offset = 0;
                for (int n; (n = readAsset(in, offset, -1)) > 0; ) offset += n;
                return hex(digest.digest());
            }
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
