// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

final class AppleServicesEnabler {
    private static final String TAG = "iDroidAppleSvc";
    private static final String STAMP_VERSION = "as-v6-fwprep-owned\n";
    private static final String SAPD_KEY = "/System/Library/LaunchDaemons/org.idroid.sapd.plist";

    static final Set<String> ENABLE_LABELS = Collections.unmodifiableSet(new HashSet<>(Arrays.asList(
            "com.apple.fairplayd.H2",
            "com.apple.fairplayd.A2",
            "com.apple.adid",
            "com.apple.akd",
            "com.apple.appleaccountd",
            "com.apple.appleidsetupd",
            "com.apple.cdpd",
            "com.apple.apsd",
            "com.apple.cloudd",
            "com.apple.amsengagementd",
            "com.apple.devicecheckd",
            "com.apple.ind",
            "com.apple.syncdefaultsd",
            "com.apple.followupd"
    )));

    static void ensureEnabled(File root) {
        ensureEnabled(root, true);
    }

    static void ensureEnabled(File root, boolean migrationSucceeded) {
        File xpcDir = new File(root, "System/Library/xpc");
        File cacheFile = new File(xpcDir, "launchd.plist");
        File origFile = new File(xpcDir, "launchd.plist.orig");
        File stampFile = new File(xpcDir, ".appleservices.enabled");
        if (!cacheFile.exists()) return;
        try {
            File sapd = sapdFile(cacheFile);
            boolean sapdReady = sapd.isFile() && sapd.canExecute() && ensureSapdHome(root);
            if (!migrationSucceeded || !origFile.exists()) {
                if (!sapdReady) removeSapdJob(cacheFile);
                return; // native restoration remains incomplete and retryable
            }
            // fwprep may have rebuilt the live cache since the last successful run.
            String state = stampFor(cacheFile, sapdReady);
            if (stampFile.exists() && state.equals(readString(stampFile))) return;
            int restored;
            try {
                restored = restoreLaunchdPlist(origFile, cacheFile, sapdReady);
            } catch (IOException | RuntimeException e) {
                if (!sapdReady) removeSapdJob(cacheFile);
                throw e;
            }
            // fwprep job owns migration of its old denies from the preserved
            // original/live tables. Java cannot distinguish those from user choices.
            writeAtomic(stampFile, stampFor(cacheFile, sapdReady).getBytes(StandardCharsets.UTF_8));
            Log.i(TAG, "Apple Services jobs restored=" + restored);
            appendJobLog(root, "apple-services: restored " + restored + " daemons; overrides owned by fwprep\n");
        } catch (Throwable t) {
            Log.w(TAG, "Failed to enable Apple Services daemons", t);
            appendJobLog(root, "apple-services: error: " + t + "\n");
        }
    }

    private static File sapdFile(File cacheFile) {
        return new File(cacheFile.getParentFile(), "../../../usr/libexec/sapd-ios");
    }

    private static String stampFor(File cacheFile, boolean sapdReady) throws IOException {
        StringBuilder state = new StringBuilder(STAMP_VERSION);
        state.append(sapdReady ? "sapd\n" : "no-sapd\n");
        try {
            byte[] digest = MessageDigest.getInstance("SHA-256").digest(readBytes(cacheFile));
            for (byte b : digest) {
                state.append(Character.forDigit((b >>> 4) & 15, 16));
                state.append(Character.forDigit(b & 15, 16));
            }
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 unavailable", e);
        }
        return state.append('\n').toString();
    }

    private static void appendJobLog(File root, String msg) {
        try {
            File logFile = new File(root.getParentFile(), "fwprep-job.log");
            try (FileOutputStream out = new FileOutputStream(logFile, true)) {
                out.write(msg.getBytes(StandardCharsets.UTF_8));
            }
        } catch (IOException ignored) {
        }
    }

    @SuppressWarnings("unchecked")
    static int restoreLaunchdPlist(File origFile, File cacheFile, boolean sapdReady) throws IOException {
        Object origObj = Bplist.read(readBytes(origFile));
        Object curObj = Bplist.read(readBytes(cacheFile));
        if (!(origObj instanceof Map) || !(curObj instanceof Map)) {
            throw new IOException("launchd.plist root is not a dict");
        }
        Map<Object, Object> origDoc = (Map<Object, Object>) origObj;
        Map<Object, Object> curDoc = (Map<Object, Object>) curObj;
        Object origLdsObj = origDoc.get("LaunchDaemons");
        Object curLdsObj = curDoc.get("LaunchDaemons");
        if (!(origLdsObj instanceof Map) || !(curLdsObj instanceof Map)) {
            throw new IOException("LaunchDaemons dict missing");
        }
        Map<Object, Object> origLds = (Map<Object, Object>) origLdsObj;
        Map<Object, Object> curLds = (Map<Object, Object>) curLdsObj;

        int restored = 0;
        for (Map.Entry<Object, Object> e : origLds.entrySet()) {
            if (!(e.getValue() instanceof Map)) continue;
            Map<Object, Object> job = (Map<Object, Object>) e.getValue();
            Object lbl = job.get("Label");
            if (!(lbl instanceof String)) continue;
            if (!ENABLE_LABELS.contains(lbl)) continue;

            Map<Object, Object> clean = new LinkedHashMap<>(job);
            clean.remove("RunAtLoad");
            clean.remove("KeepAlive");
            clean.remove("LaunchEvents");
            curLds.put(e.getKey(), clean);
            restored++;
        }

        Map<Object, Object> sapdJob = new LinkedHashMap<>();
        sapdJob.put("Label", "org.idroid.sapd");
        sapdJob.put("ProgramArguments", Arrays.asList("/usr/libexec/sapd-ios", "serve"));
        Map<Object, Object> sapdEnv = new LinkedHashMap<>();
        sapdEnv.put("SAPD_HOME", "/private/var/tmp/sapd-home");
        sapdEnv.put("HOME", "/private/var/tmp/sapd-home");
        sapdJob.put("EnvironmentVariables", sapdEnv);
        sapdJob.put("RunAtLoad", Boolean.TRUE);
        sapdJob.put("KeepAlive", Boolean.TRUE);
        sapdJob.put("ThrottleInterval", Long.valueOf(15));
        sapdJob.put("StandardOutPath", "/private/var/tmp/sapd.log");
        sapdJob.put("StandardErrorPath", "/private/var/tmp/sapd.log");
        if (sapdReady) {
            curLds.put(SAPD_KEY, sapdJob);
            restored++;
        } else {
            // An old stamp may survive removal of the separately supplied file.
            curLds.remove(SAPD_KEY);
        }

        byte[] encoded = Bplist.write(curDoc);
        if (!Arrays.equals(encoded, readBytes(cacheFile))) {
            writeAtomic(cacheFile, encoded);
        }
        return restored;
    }

    @SuppressWarnings("unchecked")
    private static void removeSapdJob(File cacheFile) throws IOException {
        Object value = Bplist.read(readBytes(cacheFile));
        if (!(value instanceof Map)) throw new IOException("launchd.plist root is not a dict");
        Map<Object, Object> doc = (Map<Object, Object>) value;
        Object jobs = doc.get("LaunchDaemons");
        if (!(jobs instanceof Map)) throw new IOException("LaunchDaemons dict missing");
        Map<Object, Object> table = (Map<Object, Object>) jobs;
        if (table.containsKey(SAPD_KEY)) {
            table.remove(SAPD_KEY);
            writeAtomic(cacheFile, Bplist.write(doc));
        }
    }

    private static boolean ensureSapdHome(File root) {
        try {
            File dir = new File(root, "private/var/tmp/sapd-home");
            if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create sapd home: " + dir);
            if (!Files.isDirectory(dir.toPath(), LinkOption.NOFOLLOW_LINKS))
                throw new IOException("sapd home is not a directory: " + dir);
            GuestFiles.chmod(dir, 0777);
            // The signer validates/fetches runtime inputs only on a real request.
            // Prepare its destination now, without following links or changing inputs.
            File cache = dir;
            for (String part : new String[]{"Library", "Caches", "ipatool", "sap", "apple-assets-v2"}) {
                cache = new File(cache, part);
                if (!cache.mkdir() && !Files.isDirectory(cache.toPath(), LinkOption.NOFOLLOW_LINKS))
                    throw new IOException("sapd cache is not a directory: " + cache);
            }
            File probe = File.createTempFile(".sapd-cache-", ".tmp", cache);
            if (!probe.delete()) throw new IOException("cannot remove sapd cache write probe");
            return true;
        } catch (IOException | SecurityException e) {
            Log.w(TAG, "Cannot prepare sapd home", e);
            appendJobLog(root, "apple-services: sapd home unavailable: " + e + "\n");
            return false;
        }
    }

    private static byte[] readBytes(File f) throws IOException {
        byte[] buf = new byte[(int) f.length()];
        try (FileInputStream in = new FileInputStream(f)) {
            int off = 0;
            while (off < buf.length) {
                int r = in.read(buf, off, buf.length - off);
                if (r < 0) break;
                off += r;
            }
        }
        return buf;
    }

    private static String readString(File f) throws IOException {
        return new String(readBytes(f), StandardCharsets.UTF_8);
    }

    private static void writeAtomic(File target, byte[] data) throws IOException {
        File tmp = new File(target.getPath() + ".as.tmp");
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(data);
            out.getFD().sync();
        }
        tmp.setReadable(true, false);
        if (!tmp.renameTo(target)) {
            tmp.delete();
            throw new IOException("rename failed for " + target);
        }
    }

    static final class RawBytes {
        final byte[] data;
        RawBytes(byte[] data) { this.data = data; }
    }

    static final class Integer128 {
        final byte[] bytes;
        Integer128(byte[] bytes) { this.bytes = bytes; }
    }

    static final class UidVal {
        final byte[] bytes;
        UidVal(byte[] bytes) { this.bytes = bytes; }
    }

    static final class DateVal {
        final double seconds;
        DateVal(double seconds) { this.seconds = seconds; }
    }

    static final class NullVal {
        static final NullVal INSTANCE = new NullVal();
    }

    static final class Bplist {
        static Object read(byte[] data) throws IOException {
            if (data.length < 40 || !new String(data, 0, 8, StandardCharsets.US_ASCII).equals("bplist00")) {
                throw new IOException("not a bplist00 file");
            }
            int tr = data.length - 32;
            int offsetIntSize = data[tr + 6] & 0xFF;
            int objectRefSize = data[tr + 7] & 0xFF;
            long numObjects = readUInt(data, tr + 8, 8);
            long topObject = readUInt(data, tr + 16, 8);
            long offsetTableOffset = readUInt(data, tr + 24, 8);
            if (numObjects < 0 || numObjects > 5_000_000L || offsetTableOffset < 8 || offsetTableOffset >= tr) {
                throw new IOException("invalid bplist00 trailer");
            }
            int n = (int) numObjects;
            int[] offsets = new int[n];
            int pos = (int) offsetTableOffset;
            for (int i = 0; i < n; i++) {
                offsets[i] = (int) readUInt(data, pos, offsetIntSize);
                pos += offsetIntSize;
            }
            Object[] cache = new Object[n];
            boolean[] decoded = new boolean[n];
            return decodeObj(data, offsets, objectRefSize, (int) topObject, cache, decoded);
        }

        private static Object decodeObj(byte[] data, int[] offsets, int refSize, int idx,
                                        Object[] cache, boolean[] decoded) throws IOException {
            if (decoded[idx]) return cache[idx];
            int off = offsets[idx];
            int marker = data[off] & 0xFF;
            int type = (marker >> 4) & 0xF;
            int info = marker & 0xF;
            Object val;
            switch (type) {
                case 0x0:
                    if (info == 0x0) val = NullVal.INSTANCE;
                    else if (info == 0x8) val = Boolean.FALSE;
                    else if (info == 0x9) val = Boolean.TRUE;
                    else val = NullVal.INSTANCE;
                    break;
                case 0x1: {
                    int sz = 1 << info;
                    if (sz == 8) val = readSInt64(data, off + 1);
                    else if (sz == 16) {
                        if (off > data.length - 17) throw new IOException("truncated 16-byte integer");
                        val = new Integer128(Arrays.copyOfRange(data, off + 1, off + 17));
                    }
                    else val = readUInt(data, off + 1, sz);
                    break;
                }
                case 0x2: {
                    int sz = 1 << info;
                    if (sz == 4) val = Float.intBitsToFloat((int) readUInt(data, off + 1, 4));
                    else val = Double.longBitsToDouble(readSInt64(data, off + 1));
                    break;
                }
                case 0x3:
                    val = new DateVal(Double.longBitsToDouble(readSInt64(data, off + 1)));
                    break;
                case 0x4: {
                    int[] lp = readCount(data, off, info);
                    byte[] b = new byte[lp[0]];
                    System.arraycopy(data, lp[1], b, 0, lp[0]);
                    val = new RawBytes(b);
                    break;
                }
                case 0x5: {
                    int[] lp = readCount(data, off, info);
                    val = new String(data, lp[1], lp[0], StandardCharsets.ISO_8859_1);
                    break;
                }
                case 0x6: {
                    int[] lp = readCount(data, off, info);
                    val = new String(data, lp[1], lp[0] * 2, StandardCharsets.UTF_16BE);
                    break;
                }
                case 0x8: {
                    int sz = info + 1;
                    byte[] b = new byte[sz];
                    System.arraycopy(data, off + 1, b, 0, sz);
                    val = new UidVal(b);
                    break;
                }
                case 0xA:
                case 0xC: {
                    int[] lp = readCount(data, off, info);
                    int count = lp[0];
                    int p = lp[1];
                    List<Object> list = new ArrayList<>(count);
                    cache[idx] = list;
                    decoded[idx] = true;
                    for (int i = 0; i < count; i++) {
                        int ref = (int) readUInt(data, p + i * refSize, refSize);
                        list.add(decodeObj(data, offsets, refSize, ref, cache, decoded));
                    }
                    return list;
                }
                case 0xD: {
                    int[] lp = readCount(data, off, info);
                    int count = lp[0];
                    int p = lp[1];
                    Map<Object, Object> map = new LinkedHashMap<>(count * 2);
                    cache[idx] = map;
                    decoded[idx] = true;
                    int valBase = p + count * refSize;
                    for (int i = 0; i < count; i++) {
                        int kref = (int) readUInt(data, p + i * refSize, refSize);
                        int vref = (int) readUInt(data, valBase + i * refSize, refSize);
                        Object k = decodeObj(data, offsets, refSize, kref, cache, decoded);
                        Object v = decodeObj(data, offsets, refSize, vref, cache, decoded);
                        map.put(k, v);
                    }
                    return map;
                }
                default:
                    throw new IOException("unsupported bplist00 marker 0x" + Integer.toHexString(marker));
            }
            cache[idx] = val;
            decoded[idx] = true;
            return val;
        }

        private static int[] readCount(byte[] data, int off, int info) throws IOException {
            if (info < 0xF) return new int[]{info, off + 1};
            int m2 = data[off + 1] & 0xFF;
            if ((m2 >> 4) != 0x1) throw new IOException("bad bplist00 length marker");
            int sz = 1 << (m2 & 0xF);
            int count = (int) readUInt(data, off + 2, sz);
            return new int[]{count, off + 2 + sz};
        }

        private static long readUInt(byte[] data, int off, int sz) {
            long v = 0;
            for (int i = 0; i < sz; i++) v = (v << 8) | (data[off + i] & 0xFFL);
            return v;
        }

        private static long readSInt64(byte[] data, int off) {
            return readUInt(data, off, 8);
        }

        static byte[] write(Object root) throws IOException {
            List<Object> objects = new ArrayList<>();
            Map<String, Integer> strDedup = new HashMap<>();
            Map<Long, Integer> intDedup = new HashMap<>();
            Integer[] boolIdx = new Integer[2];
            int topRef = collect(root, objects, strDedup, intDedup, boolIdx);
            int n = objects.size();
            int refSize = (n < 256) ? 1 : (n < 65536) ? 2 : 4;

            ByteArrayOutputStream out = new ByteArrayOutputStream(Math.max(4096, n * 16));
            out.write("bplist00".getBytes(StandardCharsets.US_ASCII));

            int[] offsets = new int[n];
            for (int i = 0; i < n; i++) {
                offsets[i] = out.size();
                encodeObj(out, objects.get(i), refSize);
            }

            int offsetTableOffset = out.size();
            int offSize = (offsetTableOffset < 256) ? 1 : (offsetTableOffset < 65536) ? 2 : 4;
            for (int i = 0; i < n; i++) {
                writeUInt(out, offsets[i], offSize);
            }

            out.write(new byte[6]);
            out.write(offSize);
            out.write(refSize);
            writeUInt(out, n, 8);
            writeUInt(out, topRef, 8);
            writeUInt(out, offsetTableOffset, 8);
            return out.toByteArray();
        }

        private static final class EncArray {
            final int[] refs;
            EncArray(int[] refs) { this.refs = refs; }
        }

        private static final class EncDict {
            final int[] krefs;
            final int[] vrefs;
            EncDict(int[] krefs, int[] vrefs) { this.krefs = krefs; this.vrefs = vrefs; }
        }

        @SuppressWarnings("unchecked")
        private static int collect(Object obj, List<Object> objects,
                                   Map<String, Integer> strDedup, Map<Long, Integer> intDedup,
                                   Integer[] boolIdx) {
            if (obj instanceof String) {
                String s = (String) obj;
                Integer existing = strDedup.get(s);
                if (existing != null) return existing;
                int id = objects.size();
                objects.add(s);
                strDedup.put(s, id);
                return id;
            }
            if (obj instanceof Boolean) {
                int b = ((Boolean) obj) ? 1 : 0;
                if (boolIdx[b] != null) return boolIdx[b];
                int id = objects.size();
                objects.add(obj);
                boolIdx[b] = id;
                return id;
            }
            if (obj instanceof Long) {
                Long l = (Long) obj;
                Integer existing = intDedup.get(l);
                if (existing != null) return existing;
                int id = objects.size();
                objects.add(l);
                intDedup.put(l, id);
                return id;
            }
            if (obj instanceof List) {
                List<Object> list = (List<Object>) obj;
                int id = objects.size();
                objects.add(null);
                int[] refs = new int[list.size()];
                for (int i = 0; i < list.size(); i++) {
                    refs[i] = collect(list.get(i), objects, strDedup, intDedup, boolIdx);
                }
                objects.set(id, new EncArray(refs));
                return id;
            }
            if (obj instanceof Map) {
                Map<Object, Object> map = (Map<Object, Object>) obj;
                int id = objects.size();
                objects.add(null);
                int[] krefs = new int[map.size()];
                int[] vrefs = new int[map.size()];
                int i = 0;
                for (Map.Entry<Object, Object> e : map.entrySet()) {
                    krefs[i] = collect(e.getKey(), objects, strDedup, intDedup, boolIdx);
                    vrefs[i] = collect(e.getValue(), objects, strDedup, intDedup, boolIdx);
                    i++;
                }
                objects.set(id, new EncDict(krefs, vrefs));
                return id;
            }
            int id = objects.size();
            objects.add(obj);
            return id;
        }

        private static void encodeObj(ByteArrayOutputStream out, Object obj, int refSize) throws IOException {
            if (obj instanceof NullVal || obj == null) {
                out.write(0x00);
            } else if (obj instanceof Boolean) {
                out.write(((Boolean) obj) ? 0x09 : 0x08);
            } else if (obj instanceof Long) {
                long v = (Long) obj;
                if (v < 0) {
                    out.write(0x13);
                    writeUInt(out, v, 8);
                } else if (v <= 0xFFL) {
                    out.write(0x10);
                    writeUInt(out, v, 1);
                } else if (v <= 0xFFFFL) {
                    out.write(0x11);
                    writeUInt(out, v, 2);
                } else if (v <= 0xFFFFFFFFL) {
                    out.write(0x12);
                    writeUInt(out, v, 4);
                } else {
                    out.write(0x13);
                    writeUInt(out, v, 8);
                }
            } else if (obj instanceof Integer128) {
                out.write(0x14);
                out.write(((Integer128) obj).bytes);
            } else if (obj instanceof Float) {
                out.write(0x22);
                writeUInt(out, Float.floatToRawIntBits((Float) obj) & 0xFFFFFFFFL, 4);
            } else if (obj instanceof Double) {
                out.write(0x23);
                writeUInt(out, Double.doubleToRawLongBits((Double) obj), 8);
            } else if (obj instanceof DateVal) {
                out.write(0x33);
                writeUInt(out, Double.doubleToRawLongBits(((DateVal) obj).seconds), 8);
            } else if (obj instanceof RawBytes) {
                byte[] b = ((RawBytes) obj).data;
                writeHeader(out, 0x4, b.length);
                out.write(b);
            } else if (obj instanceof String) {
                String s = (String) obj;
                boolean ascii = true;
                for (int i = 0; i < s.length(); i++) {
                    if (s.charAt(i) > 0x7F) { ascii = false; break; }
                }
                if (ascii) {
                    byte[] b = s.getBytes(StandardCharsets.US_ASCII);
                    writeHeader(out, 0x5, b.length);
                    out.write(b);
                } else {
                    byte[] b = s.getBytes(StandardCharsets.UTF_16BE);
                    writeHeader(out, 0x6, s.length());
                    out.write(b);
                }
            } else if (obj instanceof UidVal) {
                byte[] b = ((UidVal) obj).bytes;
                out.write(0x80 | ((b.length - 1) & 0xF));
                out.write(b);
            } else if (obj instanceof EncArray) {
                int[] refs = ((EncArray) obj).refs;
                writeHeader(out, 0xA, refs.length);
                for (int r : refs) writeUInt(out, r, refSize);
            } else if (obj instanceof EncDict) {
                EncDict d = (EncDict) obj;
                writeHeader(out, 0xD, d.krefs.length);
                for (int r : d.krefs) writeUInt(out, r, refSize);
                for (int r : d.vrefs) writeUInt(out, r, refSize);
            } else {
                throw new IOException("unsupported bplist object: " + obj.getClass());
            }
        }

        private static void writeHeader(ByteArrayOutputStream out, int type, int count) {
            if (count < 15) {
                out.write((type << 4) | count);
            } else {
                out.write((type << 4) | 0xF);
                if (count <= 0xFF) {
                    out.write(0x10);
                    writeUInt(out, count, 1);
                } else if (count <= 0xFFFF) {
                    out.write(0x11);
                    writeUInt(out, count, 2);
                } else {
                    out.write(0x12);
                    writeUInt(out, count, 4);
                }
            }
        }

        private static void writeUInt(ByteArrayOutputStream out, long v, int sz) {
            for (int i = sz - 1; i >= 0; i--) {
                out.write((int) ((v >>> (i * 8)) & 0xFFL));
            }
        }
    }
}
