// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;
import android.os.Debug;
import android.system.Os;
import java.io.*;
import java.util.zip.*;

// One fresh directory per ART invocation. Only aggregate counters leave the process.
public final class ComponentCheck {
    private static final String PREFIX = "assets/gpu/reims-graphics.bundle/";
    private static long counter(String name) {
        String value = Debug.getRuntimeStat("art.gc." + name);
        return value == null ? -1 : Long.parseLong(value);
    }
    private static void run(String phase, File source, File root, File stamp) throws Exception {
        long gc = counter("gc-count"), alloc = counter("bytes-allocated");
        long cpu = Debug.threadCpuTimeNanos(), wall = System.nanoTime();
        int n = BundleAssets.install(source, PREFIX, root, false, (file, mode) -> {
            try { Os.chmod(file.getPath(), mode); }
            catch (android.system.ErrnoException e) { throw new IOException(e); }
        }, stamp);
        wall = System.nanoTime() - wall;
        cpu = Debug.threadCpuTimeNanos() - cpu;
        long end = counter("bytes-allocated"), g = counter("gc-count");
        if (n == 0 || !stamp.isFile()) throw new IOException("bundle/stamp absent");
        System.out.println(phase + " " + n + " " + cpu + " " + wall + " " +
                (alloc < 0 || end < alloc ? -1 : end - alloc) + " " + (gc < 0 ? -1 : g - gc));
    }
    public static void main(String[] args) throws Exception {
        File source = new File(args[0]), dir = new File(args[1]);
        if (!dir.mkdir()) throw new IOException("need fresh directory");
        File root = new File(dir, "bundle"), stamp = new File(dir, "test.stamp");
        run("fresh", source, root, stamp);
        if (!stamp.delete()) throw new IOException("missing test stamp");
        run("compare", source, root, stamp);
        run("hit", source, root, stamp);
        byte[] data = new byte[32768];
        int n = 0;
        long bytes = 0;
        try (ZipFile apk = new ZipFile(source)) {
            java.util.Enumeration<? extends ZipEntry> all = apk.entries();
            while (all.hasMoreElements()) {
                ZipEntry e = all.nextElement();
                if (e.isDirectory() || !e.getName().startsWith(PREFIX)) continue;
                File out = new File(root,e.getName().substring(PREFIX.length()));
                if (!out.getCanonicalPath().startsWith(root.getCanonicalPath()+"/")) throw new IOException();
                CRC32 check = new CRC32();
                try (FileInputStream stream = new FileInputStream(out)) {
                    for (int k; (k = stream.read(data)) > 0;) check.update(data,0,k);
                }
                if (e.getSize() != out.length() || e.getCrc() != check.getValue()) throw new IOException("mismatch");
                n++;
                bytes += e.getSize();
            }
        }
        System.out.println("verified " + n + " " + bytes);
    }
}
