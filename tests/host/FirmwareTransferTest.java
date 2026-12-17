// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import com.sun.net.httpserver.HttpServer;
import java.io.*;
import java.lang.reflect.*;
import java.net.InetSocketAddress;
import java.nio.*;
import java.nio.channels.*;
import java.nio.file.*;
import java.util.*;
import java.util.concurrent.atomic.*;

/** Real FirmwareDownload HTTP ranges, file writes and checkpoint publication. */
public final class FirmwareTransferTest {
    static final long CHUNK = 32L << 20;
    static final AtomicBoolean interrupt = new AtomicBoolean();
    static final AtomicInteger requests = new AtomicInteger();

    static void check(boolean ok, String why) {
        if (!ok) throw new AssertionError(why);
    }

    static byte value(long at) { return (byte) ((at * 37) ^ (at >>> 7)); }

    static final class ShortChannel extends FileChannel {
        final FileChannel file;
        final Set<ByteBuffer> views = Collections.newSetFromMap(new IdentityHashMap<>());
        int capacity;
        ShortChannel(Path path) throws IOException {
            file = FileChannel.open(path, StandardOpenOption.READ, StandardOpenOption.WRITE, StandardOpenOption.CREATE);
        }
        @Override public int write(ByteBuffer b, long at) throws IOException {
            views.add(b);
            capacity = Math.max(capacity, b.capacity());
            int limit = b.limit();
            b.limit(b.position() + Math.min(997, b.remaining()));
            try { return file.write(b, at); }
            finally { b.limit(limit); }
        }
        @Override public void force(boolean meta) throws IOException { file.force(meta); }
        @Override public int read(ByteBuffer b, long at) throws IOException { return file.read(b, at); }
        @Override public int read(ByteBuffer b) throws IOException { return file.read(b); }
        @Override public long read(ByteBuffer[] b, int o, int n) throws IOException { return file.read(b, o, n); }
        @Override public int write(ByteBuffer b) throws IOException { return file.write(b); }
        @Override public long write(ByteBuffer[] b, int o, int n) throws IOException { return file.write(b, o, n); }
        @Override public long position() throws IOException { return file.position(); }
        @Override public FileChannel position(long n) throws IOException { file.position(n); return this; }
        @Override public long size() throws IOException { return file.size(); }
        @Override public FileChannel truncate(long n) throws IOException { file.truncate(n); return this; }
        @Override public long transferTo(long p, long n, WritableByteChannel to) throws IOException { return file.transferTo(p, n, to); }
        @Override public long transferFrom(ReadableByteChannel from, long p, long n) throws IOException { return file.transferFrom(from, p, n); }
        @Override public MappedByteBuffer map(MapMode m, long p, long n) throws IOException { return file.map(m, p, n); }
        @Override public FileLock lock(long p, long n, boolean shared) throws IOException { return file.lock(p, n, shared); }
        @Override public FileLock tryLock(long p, long n, boolean shared) throws IOException { return file.tryLock(p, n, shared); }
        @Override protected void implCloseChannel() throws IOException { file.close(); }
    }

    static Object call(Method method, Object receiver, Object... args) throws Exception {
        method.setAccessible(true);
        try { return method.invoke(receiver, args); }
        catch (InvocationTargetException e) {
            if (e.getCause() instanceof Exception) throw (Exception) e.getCause();
            throw e;
        }
    }

    static Method method(String name) {
        for (Method m : FirmwareDownload.class.getDeclaredMethods()) if (m.getName().equals(name)) return m;
        throw new AssertionError(name);
    }

    static void verify(Path path, long size, long data) throws IOException {
        check(Files.size(path) == size, "output size changed");
        try (InputStream in = Files.newInputStream(path)) {
            byte[] b = new byte[4096];
            long at = 0;
            for (int n; (n = in.read(b)) != -1; ) {
                for (int i = 0; i < n; i++) check(b[i] == value(data + at + i), "range or short-write corruption at " + (at + i));
                at += n;
            }
        }
    }

    public static void main(String[] args) throws Exception {
        Path dir = Files.createTempDirectory("firmware-transfer-");
        HttpServer server = HttpServer.create(new InetSocketAddress("127.0.0.1", 0), 0);
        Device.CURRENT.ipswUrl = "http://127.0.0.1:" + server.getAddress().getPort() + "/fixture";
        server.createContext("/fixture", exchange -> {
            requests.incrementAndGet();
            String[] range = exchange.getRequestHeaders().getFirst("Range").substring(6).split("-");
            long from = Long.parseLong(range[0]), to = Long.parseLong(range[1]);
            exchange.getResponseHeaders().set("Content-Range", "bytes " + from + "-" + to + "/" + Device.CURRENT.ipswSize);
            exchange.sendResponseHeaders(206, to - from + 1);
            long end = interrupt.getAndSet(false) ? Math.min(to + 1, from + 100003) : to + 1;
            try (OutputStream out = exchange.getResponseBody()) {
                byte[] b = new byte[4093];
                for (long at = from; at < end; ) {
                    int n = (int) Math.min(b.length, end - at);
                    for (int i = 0; i < n; i++) b[i] = value(at + i);
                    out.write(b, 0, n);
                    at += n;
                }
            } catch (IOException expectedOnInterruptedReply) { /* Deliberately truncated HTTP body. */ }
            finally { exchange.close(); }
        });
        server.start();
        android.content.Context context = new android.content.Context(dir.toFile());
        FirmwareDownload.Member member = new FirmwareDownload.Member();
        member.name = "fixture";
        member.data = 17;
        member.compressedSize = 400003;
        Method fetch = method("fetchChunk");
        Object buffer = fetch.getParameterTypes()[5] == ByteBuffer.class ? ByteBuffer.allocate(128 << 10) : new byte[1 << 20];
        try {
            Path partial = dir.resolve("partial"), checkpoint = dir.resolve("partial.log");
            long[] got = {0};
            FirmwareDownload downloader = new FirmwareDownload(context);
            FirmwareDownload.status.done = 0;
            try (ShortChannel out = new ShortChannel(partial); FileOutputStream log = new FileOutputStream(checkpoint.toFile(), true)) {
                interrupt.set(true);
                try {
                    call(fetch, downloader, member, 0, got, out, log, buffer, new AtomicReference<IOException>());
                    throw new AssertionError("truncated response did not fail");
                } catch (IOException expected) {
                    check(got[0] == 100003, "lost partial checkpoint");
                }
                call(fetch, downloader, member, 0, got, out, log, buffer, new AtomicReference<IOException>());
                check(got[0] == member.compressedSize, "retry did not resume");
                verify(partial, member.compressedSize, member.data);
                check(Files.readString(checkpoint).equals("0+100003\n0\n"), "checkpoint order changed");
                int before = requests.get();
                call(fetch, downloader, member, 0, got, out, log, buffer, new AtomicReference<IOException>());
                check(requests.get() == before, "complete chunk requested again");
                FirmwareDownload paused = new FirmwareDownload(context);
                paused.stop();
                try {
                    call(fetch, paused, member, 0, new long[]{0}, out, log, buffer, new AtomicReference<IOException>());
                    throw new AssertionError("paused fetch proceeded");
                } catch (IOException expected) {
                    check(requests.get() == before, "pause issued a request");
                }
            }
            // Exercise the real worker, retaining its view across a chunk boundary.
            member.compressedSize = CHUNK + 137;
            Path full = dir.resolve("full"), fullLog = dir.resolve("full.log");
            FirmwareDownload.status.done = 0;
            try (ShortChannel out = new ShortChannel(full); FileOutputStream log = new FileOutputStream(fullLog.toFile())) {
                long[] chunks = {0, 0};
                call(method("download"), new FirmwareDownload(context), member, out, log, Arrays.asList(0, 1), chunks);
                verify(full, member.compressedSize, member.data);
                check(chunks[0] == CHUNK && chunks[1] == 137, "worker chunk offsets changed");
                check(Files.readString(fullLog).equals("0\n1\n"), "complete checkpoint changed");
                check(FirmwareDownload.status.done == member.compressedSize, "progress changed");
                check(out.views.size() == 1 && out.capacity == (128 << 10),
                        "transfer-view reuse: views=" + out.views.size() + " capacity=" + out.capacity);
                System.out.println("FirmwareTransferTest passed: retry, short writes, range end, pause, checkpoints; worker views=1 bytes=131072");
            }
        } finally {
            server.stop(0);
            try (java.util.stream.Stream<Path> paths = Files.walk(dir)) {
                paths.sorted(Comparator.reverseOrder()).forEach(p -> { try { Files.delete(p); } catch (IOException e) { throw new java.io.UncheckedIOException(e); } });
            }
        }
    }
}
