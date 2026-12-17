# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the retained haptic admission, first record and macOS skip in Actions."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HARNESS = r"""
import java.io.*;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.*;

class Context {
    final File home;
    final CountDownLatch probing = new CountDownLatch(1), release = new CountDownLatch(1);
    boolean fail, mac;
    Context(File home) { this.home = home; }
    Context getApplicationContext() { return this; }
}
enum Device {
    PHONE, MAC;
    static Device current(Context c) { return c.mac ? MAC : PHONE; }
    File home(Context c) { return c.home; }
}
class Kernel { static File home(Context c) { return c.home; } }
class ProcessIdentity { static int myUid() { return 1; } }
class HomeReady { static boolean isSince(Context c, int ms) { return true; } }
class Haptics {
    static HapticDetector.Sink of(Context c) {
        c.probing.countDown();
        Test.await(c.release);
        if (c.fail) throw new IllegalStateException("probe failure");
        return new HapticDetector.Sink() {
            public void tap(float a,float b) {}
            public void sustain(float a,float b) {}
            public void sustainEnd() {}
        };
    }
}
class HapticDetector {
    interface Sink { void tap(float a,float b); void sustain(float a,float b); void sustainEnd(); }
    HapticDetector(int rate, Sink sink) {}
    boolean active() { return false; }
    void end() {}
    void feed(byte[] bytes, int count) {
        if (count != 1 || bytes[0] != 42) throw new AssertionError("first record corrupted");
        Test.records.incrementAndGet();
        Test.fed.countDown();
    }
}
class Log { static void w(String tag,String message,Exception error) {} }
class SystemClock { static long uptimeMillis() { return 0; } }
class HandlerThread {
    final ExecutorService queue = Executors.newSingleThreadExecutor(r -> {
        Thread t = new Thread(r); t.setDaemon(true); return t;
    });
    HandlerThread(String name) {}
    void start() {}
    HandlerThread getLooper() { return this; }
    void quit() { queue.shutdown(); }
}
class Handler {
    final HandlerThread owner;
    Handler(HandlerThread owner) { this.owner = owner; }
    boolean post(Runnable r) { owner.queue.execute(r); return true; }
    boolean postAtTime(Runnable r,long when) { return post(r); }
}
class ErrnoException extends Exception {}
class StructPollfd { FileDescriptor fd; short events; }
class OsConstants { static final int POLLIN=1, SHUT_RDWR=2; }
class Os {
    static final Map<FileDescriptor, LocalSocket> sockets = new ConcurrentHashMap<>();
    static int poll(StructPollfd[] polls, int timeout) throws ErrnoException {
        LocalSocket s = sockets.get(polls[0].fd);
        try {
            synchronized (s) {
                long end = System.currentTimeMillis() + timeout;
                while (!s.closed && s.records.isEmpty()) {
                    long left = end - System.currentTimeMillis();
                    if (timeout >= 0 && left <= 0) return 0;
                    s.wait(timeout < 0 ? 0 : left);
                }
            }
        } catch (InterruptedException e) { throw new ErrnoException(); }
        return 1;
    }
    static int read(FileDescriptor fd, byte[] bytes, int offset, int count) throws ErrnoException, InterruptedIOException {
        LocalSocket s = sockets.get(fd);
        synchronized (s) {
            if (s.records.isEmpty()) return 0;
            bytes[offset] = s.records.removeFirst();
            return 1;
        }
    }
    static void shutdown(FileDescriptor fd,int how) throws ErrnoException {
        LocalSocket s = sockets.get(fd);
        synchronized (s) { s.closed=true; s.notifyAll(); }
        LocalServerSocket server = LocalServerSocket.live;
        if (server != null && server.bound == s) server.pending.offer(LocalServerSocket.STOP);
    }
}
class LocalSocketAddress {
    enum Namespace { FILESYSTEM }
    LocalSocketAddress(String path,Namespace n) {}
}
class Credentials { int getUid() { return 1; } }
class LocalSocket implements AutoCloseable {
    static final int SOCKET_SEQPACKET=5;
    final FileDescriptor fd = new FileDescriptor();
    final ArrayDeque<Byte> records = new ArrayDeque<>();
    boolean closed;
    LocalSocket(int type) { Os.sockets.put(fd,this); }
    void bind(LocalSocketAddress addr) throws IOException { Test.binds.incrementAndGet(); }
    FileDescriptor getFileDescriptor() { return fd; }
    Credentials getPeerCredentials() { return new Credentials(); }
    void send() { synchronized (this) { records.add((byte)42); notifyAll(); } }
    public void close() throws IOException {
        try { Os.shutdown(fd,2); } catch (ErrnoException e) { throw new IOException(e); }
        Test.closed.countDown();
    }
}
class LocalServerSocket implements AutoCloseable {
    static final LocalSocket STOP = new LocalSocket(5);
    static volatile LocalServerSocket live;
    final BlockingQueue<LocalSocket> pending = new LinkedBlockingQueue<>();
    final LocalSocket bound;
    LocalServerSocket(FileDescriptor fd) throws IOException {
        bound=Os.sockets.get(fd); live=this; Test.listening.countDown();
    }
    FileDescriptor getFileDescriptor() { return bound.fd; }
    boolean first = true;
    LocalSocket accept() throws IOException {
        if (first && Test.queueBeforeAccept) {
            Test.await(Test.allowAccept);
            Test.check(!pending.isEmpty());
        }
        first = false;
        Test.accepting.countDown();
        try {
            LocalSocket s=pending.take();
            if (s==STOP) throw new IOException("closed");
            return s;
        } catch (InterruptedException e) { throw new IOException(e); }
    }
    public void close() throws IOException { bound.close(); Test.stopped.countDown(); }
}
class Test {
    static boolean queueBeforeAccept;
    static final CountDownLatch allowAccept = new CountDownLatch(1);
    static final AtomicInteger binds=new AtomicInteger(), records=new AtomicInteger();
    static final CountDownLatch listening=new CountDownLatch(1), accepting=new CountDownLatch(1),
        stopped=new CountDownLatch(1), fed=new CountDownLatch(1), closed=new CountDownLatch(1);
    static void check(boolean b) { if(!b) throw new AssertionError(); }
    static void await(CountDownLatch latch) {
        try { check(latch.await(3,TimeUnit.SECONDS)); }
        catch (InterruptedException e) { throw new AssertionError(e); }
    }
    public static void main(String[] args) throws Exception {
        Context c=new Context(new File(args[1]));
        String mode=args[0];
        c.mac=mode.equals("mac");
        queueBeforeAccept=mode.equals("queued");
        c.release.countDown();
        HapticLink link=HapticLink.open(c,()->0);
        if (c.mac) { check(link==null && binds.get()==0 && c.probing.getCount()==1); return; }
        check(link!=null && binds.get()==1);
        await(c.probing);
        await(listening);
        if (mode.equals("close")) {
            link.close();
            await(stopped);
        } else {
            if (mode.equals("idle")) await(accepting);
            LocalSocket peer=new LocalSocket(5);
            peer.send();
            LocalServerSocket.live.pending.offer(peer);
            allowAccept.countDown();
            await(fed);
            check(records.get()==1);
            link.close();
            await(stopped);
        }
        System.out.println("haptic startup: "+mode+" passed");
    }
}
"""


def main():
    path = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "app/src/dev/idroid/panel/HapticLink.java"
    source = path.read_text(encoding="utf-8")
    source = re.sub(r"^package .*;\n|^import android\..*;\n", "", source, flags=re.M)
    source = source.replace("android.os.Process.myUid()", "ProcessIdentity.myUid()")
    with tempfile.TemporaryDirectory(prefix="haptic-startup-") as tmp:
        root = Path(tmp)
        (root / "HapticLink.java").write_text(source, encoding="utf-8")
        (root / "Test.java").write_text(HARNESS, encoding="utf-8")
        subprocess.run(["javac", "-d", tmp, str(root / "HapticLink.java"), str(root / "Test.java")], check=True)
        for scenario in ("close", "idle", "queued", "mac"):
            subprocess.run(["java", "-cp", tmp, "Test", scenario, tmp], check=True, timeout=12)


if __name__ == "__main__":
    main()
