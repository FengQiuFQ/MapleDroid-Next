# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise real boot admission and exit watcher with deterministic JVM I/O doubles."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CASES = ('live-panel', 'live-no-panel', 'dead-stale-panel', 'dead-no-panel',
         'reattach-phone', 'reattach-video', 'reattach-mac', 'reattach-pad',
         'fresh', 'shutting-down', 'missing-firmware', 'panel-lingers', 'panel-stuck',
         'intent-halt-marker', 'intent-restart-marker', 'intent-halt-status',
         'intent-restart-status', 'unknown-marker', 'marker-over-status',
         'watcher-halt-handoff', 'watcher-restart-handoff', 'stale-watcher',
         'audio-lingers', 'audio-stuck', 'rejected-halt-marker',
         'rejected-restart-marker', 'rejected-empty-marker')

CLOCK = '''package android.os;
public class SystemClock {
    static long now;
    public static long uptimeMillis() { return now; }
    public static void sleep(long ms) { now += ms; }
}
'''

HARNESS = r'''
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.lang.management.ManagementFactory;
import java.lang.management.ThreadInfo;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

class Context {
    boolean firmware = true, panel, cleaned, stuck, speaker, speakerStuck;
    int linger, afterCleanup, speakerProbes;
    final File home;
    Device device = Device.PHONE;
    Context() throws IOException { home = Files.createTempDirectory("launchd-home-").toFile(); }
}
enum Device {
    PHONE, PAD, MAC;
    static Device current(Context c) { return c.device; }
    boolean ios() { return this != MAC; }
}
class WifiLink { static void start(Context c) {} }
class ExitReport { static void finish() {} }
class NetworkLink { static void start(Context c, File home) {} }
class AndroidFolder { static void start(Context c, Device device) {} }
class BluetoothLink { static void stop() {} }
class PanelLink { static File socketPath(Context c) { return new File(c.home, "panel.sock"); } }
class AudioLink { static File socketPath(Context c) { return new File(c.home, "audio.sock"); } }
class Log {
    static CountDownLatch accepted, proceed;
    static void i(String tag, String message) {
        if (accepted == null || !message.startsWith("iOS ended itself:")) return;
        accepted.countDown();
        try {
            if (!proceed.await(3, TimeUnit.SECONDS)) throw new AssertionError("watcher gate timeout");
        } catch (InterruptedException e) { throw new AssertionError(e); }
    }
    static void w(String tag, String message) {}
}
class VideoDecoderLink {
    static int reattachments;
    boolean closed;
    static VideoDecoderLink reattach(File home) {
        ++reattachments;
        return new VideoDecoderLink();
    }
}
class Child extends Process {
    final boolean alive;
    final int status;
    volatile Thread watcher;
    Child(boolean alive) { this(alive, 9); }
    Child(boolean alive, int status) { this.alive = alive; this.status = status; }
    public boolean isAlive() { return alive; }
    public int waitFor() { watcher = Thread.currentThread(); return exitValue(); }
    public int exitValue() { if (alive) throw new IllegalThreadStateException(); return status; }
    public void destroy() { throw new AssertionError("admission destroyed launchd"); }
    public OutputStream getOutputStream() { return new ByteArrayOutputStream(); }
    public InputStream getInputStream() { return new ByteArrayInputStream(new byte[0]); }
    public InputStream getErrorStream() { return getInputStream(); }
}
class Kernel {
    enum State { NO_FIRMWARE, RUNNING, FAILED, FRESH_BOOT }
    static final String TAG = "test";
    static final long PANEL_GONE_MS = 5000;
    static final int HALT_STATUS = 'H', RESTART_STATUS = 'R';
    static Process process;
    static boolean shuttingDown, publish;
    static int generation = 7, probes, preCleanupProbes, cleanups, shutdowns;
    static String activeMacPanelSpec;
    static VideoDecoderLink video;
    static Context current;
    static final Object bootLock = new Object();
    interface EndListener { void onEnd(boolean restart); }
    static volatile EndListener onEnd;
    static boolean hasFirmware(Context c) { return c.firmware; }
    static File home(Context c) { return c.home; }
    static boolean panelAnswers(Context c) {
        ++probes;
        if (!c.cleaned) { ++preCleanupProbes; return c.panel; }
        ++c.afterCleanup;
        return c.panel && (c.stuck || c.afterCleanup <= c.linger);
    }
    static String savedMacPanelSpec(Context c) { return "saved-mac-panel"; }
    static boolean socketAnswers(File path) { return recoveryEndpointBusy(path); }
    static boolean recoveryEndpointBusy(File path) {
        if (path.equals(PanelLink.socketPath(current))) return panelAnswers(current);
        if (!path.equals(AudioLink.socketPath(current))) throw new AssertionError("unexpected endpoint");
        ++current.speakerProbes;
        return current.speaker && (current.speakerStuck || current.speakerProbes <= 3);
    }
    static void closeVideo() {
        if (video != null) video.closed = true;
        video = null;
    }
    static void killAll() {
        ++cleanups;
        current.cleaned = true;
        closeVideo();
    }
    static synchronized void shutdown() {
        ++shutdowns;
        killAll();
        process = null;
    }
    static synchronized State invoke(Context c) { return boot(c, false); }
    static synchronized State boot(Context c) { return boot(c, false); }
    static void startWatcher(Context c, Child p) {
        watchEnd(c, p, new File(c.home, "ikernel.reboot"), generation);
    }
    ADMISSION
    REQUEST
    WATCHER
}
public class Test {
    static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }
    static void joinWatcher(Child p) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(3);
        while (p.watcher == null && System.nanoTime() < deadline) Thread.yield();
        check(p.watcher != null, "watcher did not start");
        p.watcher.join(3000);
        check(!p.watcher.isAlive(), "watcher did not finish");
    }
    static void marker(Context c, String value) throws IOException {
        Files.write(new File(c.home, "ikernel.reboot").toPath(), value.getBytes(StandardCharsets.US_ASCII));
    }
    static void awaitBlocked(Thread thread, Thread owner) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(3);
        while (System.nanoTime() < deadline) {
            ThreadInfo info = ManagementFactory.getThreadMXBean().getThreadInfo(thread.getId());
            if (info != null && info.getThreadState() == Thread.State.BLOCKED
                    && info.getLockOwnerId() == owner.getId()) return;
            Thread.yield();
        }
        throw new AssertionError("recovery did not reach the gated watcher lock");
    }
    static void exercise(String mode, Context c) throws Exception {
        c.panel = !mode.equals("live-no-panel") && !mode.equals("dead-no-panel")
                && !mode.equals("fresh");
        if (mode.startsWith("live")) Kernel.process = new Child(true);
        if (mode.startsWith("dead") || mode.startsWith("panel-") || mode.startsWith("audio-"))
            Kernel.process = new Child(false);
        if (mode.equals("panel-lingers")) c.linger = 3;
        if (mode.equals("panel-stuck")) c.stuck = true;
        if (mode.startsWith("audio-")) c.speaker = true;
        if (mode.equals("audio-stuck")) c.speakerStuck = true;
        if (mode.equals("reattach-mac")) c.device = Device.MAC;
        if (mode.equals("reattach-pad")) c.device = Device.PAD;
        Kernel.shuttingDown = mode.equals("shutting-down");
        c.firmware = !mode.equals("missing-firmware");
        VideoDecoderLink existing = null;
        if (mode.startsWith("live") || mode.startsWith("dead") || mode.equals("reattach-video")) {
            existing = new VideoDecoderLink();
            Kernel.video = existing;
        }
        if (mode.startsWith("intent-")) {
            boolean restart = mode.contains("restart");
            Child p = new Child(false, mode.endsWith("status") ? (restart ? 'R' : 'H') : 9);
            Kernel.process = p;
            if (mode.endsWith("marker")) marker(c, restart ? "restart" : "halt");
            check(Kernel.invoke(c) == Kernel.State.RUNNING, mode + ": boot stole requested exit");
            check(Kernel.generation == 7 && Kernel.cleanups == 0, mode + ": intent mutated");
            final int[] notified = {0};
            Kernel.onEnd = value -> {
                check(!Thread.holdsLock(Kernel.class), "callback holds admission lock");
                check(value == restart, mode + ": wrong exit request");
                ++notified[0];
            };
            Kernel.startWatcher(c, p);
            joinWatcher(p);
            check(notified[0] == 1 && Kernel.shutdowns == 1 && Kernel.process == null,
                    mode + ": requested exit not completed");
            return;
        }
        if (mode.equals("unknown-marker")) {
            Kernel.process = new Child(false, 'R');
            marker(c, "unknown");
        }
        if (mode.startsWith("rejected-")) {
            Child p = new Child(false, mode.contains("halt") ? 'H' : 'R');
            Kernel.process = p;
            marker(c, mode.contains("empty") ? "" : "unknown");
            Kernel.startWatcher(c, p);
            joinWatcher(p);
            check(Kernel.shutdowns == 0, mode + ": rejected exit triggered shutdown");
            check(Kernel.invoke(c) == Kernel.State.FRESH_BOOT,
                    mode + ": recovery deferred to a finished watcher");
            return;
        }
        if (mode.equals("marker-over-status")) {
            Child p = new Child(false, 'R');
            Kernel.process = p;
            marker(c, "halt");
            final int[] notified = {0};
            Kernel.onEnd = restart -> { check(!restart, "marker lost precedence"); ++notified[0]; };
            Kernel.startWatcher(c, p);
            joinWatcher(p);
            check(notified[0] == 1 && Kernel.shutdowns == 1, "marker not handled");
            return;
        }
        if (mode.startsWith("watcher-")) {
            Child p = new Child(false, 9);
            Kernel.process = p;
            marker(c, mode.contains("restart") ? "restart" : "halt");
            Log.accepted = new CountDownLatch(1);
            Log.proceed = new CountDownLatch(1);
            Kernel.publish = true;
            Kernel.onEnd = restart -> {};
            Kernel.startWatcher(c, p);
            check(Log.accepted.await(3, TimeUnit.SECONDS), "watcher did not accept request");
            AtomicReference<Kernel.State> result = new AtomicReference<>();
            Thread recovery = new Thread(() -> result.set(Kernel.invoke(c)), "recovery");
            recovery.start();
            awaitBlocked(recovery, p.watcher);
            Log.proceed.countDown();
            recovery.join(3000);
            joinWatcher(p);
            check(!recovery.isAlive() && result.get() == Kernel.State.FRESH_BOOT,
                    mode + ": recovery did not complete");
            check(Kernel.process != null && Kernel.process.isAlive(),
                    mode + ": accepted watcher killed successor");
            check(Kernel.shutdowns == 1, mode + ": wrong teardown count");
            return;
        }
        if (mode.equals("stale-watcher")) {
            Child old = new Child(false);
            Kernel.process = new Child(true);
            existing = new VideoDecoderLink();
            Kernel.video = existing;
            Kernel.startWatcher(c, old);
            joinWatcher(old);
            check(!existing.closed && Kernel.cleanups == 0 && Kernel.process.isAlive(),
                    "stale watcher changed successor");
            return;
        }
        Process original = Kernel.process;
        Kernel.State result = Kernel.invoke(c);
        boolean fresh = mode.startsWith("dead") || mode.equals("fresh")
                || mode.equals("panel-lingers") || mode.equals("audio-lingers") || mode.equals("unknown-marker");
        boolean stuck = mode.equals("panel-stuck") || mode.equals("audio-stuck");
        Kernel.State expected = fresh ? Kernel.State.FRESH_BOOT :
                Kernel.shuttingDown || stuck ? Kernel.State.FAILED :
                !c.firmware ? Kernel.State.NO_FIRMWARE : Kernel.State.RUNNING;
        check(result == expected, mode + ": " + result + " != " + expected);
        check(Kernel.cleanups == (fresh || stuck ? 1 : 0), mode + ": cleanup count");
        check(Kernel.generation == (fresh || stuck ? 8 : 7), mode + ": boot generation changed");
        check(Kernel.process == original, mode + ": admission replaced process handle");
        if (mode.startsWith("live") || mode.startsWith("dead") || mode.startsWith("panel-") || mode.startsWith("audio-")
                || mode.equals("unknown-marker") || Kernel.shuttingDown || !c.firmware) {
            check(Kernel.preCleanupProbes == 0, mode + ": probed a known launchd before cleanup");
        } else check(Kernel.preCleanupProbes == 1, mode + ": missing reattach probe");
        if (mode.equals("panel-lingers")) check(c.afterCleanup == 4, "panel handoff was not awaited");
        if (mode.equals("audio-lingers")) check(c.speakerProbes == 4, "speaker handoff was not awaited");
        if (stuck) check(android.os.SystemClock.uptimeMillis() == Kernel.PANEL_GONE_MS,
                "stuck endpoint did not consume the bounded deadline");
        if (existing != null) {
            check(existing.closed == fresh, mode + ": decoder lifetime");
            if (!fresh) check(Kernel.video == existing, mode + ": existing session replaced");
        }
        int reattachments = mode.equals("reattach-phone") ? 1 : 0;
        check(VideoDecoderLink.reattachments == reattachments, mode + ": decoder reattach count");
        if (mode.equals("reattach-mac"))
            check("saved-mac-panel".equals(Kernel.activeMacPanelSpec), mode + ": lost panel geometry");
    }
    public static void main(String[] args) throws Exception {
        Thread.setDefaultUncaughtExceptionHandler((t, e) -> { e.printStackTrace(); System.exit(1); });
        Context c = new Context();
        Kernel.current = c;
        try {
            exercise(args[0], c);
            System.out.println("launchd recovery: " + args[0] + " ok");
        } finally {
            new File(c.home, "ikernel.reboot").delete();
            c.home.delete();
        }
    }
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=ROOT / 'app/src/dev/idroid/panel/Kernel.java')
    parser.add_argument('--case', choices=CASES, action='append')
    args = parser.parse_args()
    source = args.source.read_text(encoding='utf-8')
    start = source.index('    private static State boot(Context c, boolean safe) {')
    end = source.index('        BootStats boot =', start)
    # Preserve every production admission branch. Substitute only native guest creation.
    admission = source[start:end] + '''        if (publish) process = new Child(true);
        return State.FRESH_BOOT;
    }
'''
    helper = ''
    if '    private static String requestedEnd(' in source:
        start = source.index('    private static String requestedEnd(')
        helper = source[start:source.index('    /** Reports on a boot that ended', start)]
    start = source.index('    private static void watchEnd(')
    watcher = source[start:source.index('    /** Powers the phone off:', start)]
    harness = HARNESS.replace('    ADMISSION', admission).replace('    REQUEST', helper).replace('    WATCHER', watcher)
    cases = args.case or CASES
    with tempfile.TemporaryDirectory(prefix='launchd-recovery-') as directory:
        path = Path(directory)
        clock = path / 'android/os/SystemClock.java'
        clock.parent.mkdir(parents=True)
        clock.write_text(CLOCK, encoding='utf-8')
        (path / 'Test.java').write_text(harness, encoding='utf-8')
        subprocess.run(['javac', '--release', '8', '-Xlint:all', '-Xlint:-options',
                        '-d', str(path), str(clock), str(path / 'Test.java')], check=True)
        for case in cases:
            subprocess.run(['java', '-cp', str(path), 'Test', case], check=True, timeout=10)
    print(f'launchd recovery: {len(cases)}/{len(cases)} admission/watcher scenarios passed')


if __name__ == '__main__':
    main()
