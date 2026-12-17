# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise Kernel.boot admission up to fresh-boot setup with JVM I/O doubles."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CASES = ('live-panel', 'live-no-panel', 'dead-stale-panel', 'dead-no-panel',
         'reattach-phone', 'reattach-video', 'reattach-mac', 'reattach-pad',
         'fresh', 'shutting-down', 'missing-firmware')

HARNESS = r'''
import java.io.*;

class Context {
    boolean firmware = true;
    boolean panel;
    Device device = Device.PHONE;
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
    Child(boolean alive) { this.alive = alive; }
    public boolean isAlive() { return alive; }
    public int waitFor() { return exitValue(); }
    public int exitValue() { if (alive) throw new IllegalThreadStateException(); return 9; }
    public void destroy() { throw new AssertionError("admission destroyed launchd"); }
    public OutputStream getOutputStream() { return new ByteArrayOutputStream(); }
    public InputStream getInputStream() { return new ByteArrayInputStream(new byte[0]); }
    public InputStream getErrorStream() { return getInputStream(); }
}
class Kernel {
    enum State { NO_FIRMWARE, RUNNING, FAILED, FRESH_BOOT }
    static Process process;
    static boolean shuttingDown;
    static int generation = 7, probes, cleanups;
    static String activeMacPanelSpec;
    static VideoDecoderLink video;
    static final Object bootLock = new Object();
    static boolean hasFirmware(Context c) { return c.firmware; }
    static File home(Context c) { return new File("unused-test-home"); }
    static boolean panelAnswers(Context c) { ++probes; return c.panel; }
    static String savedMacPanelSpec(Context c) { return "saved-mac-panel"; }
    static void killAll() {
        ++cleanups;
        if (video != null) video.closed = true;
        video = null;
    }
    static State invoke(Context c) { return boot(c, false); }
    ADMISSION
}
public class Test {
    static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }
    public static void main(String[] args) {
        String mode = args[0];
        Context c = new Context();
        c.panel = !mode.equals("live-no-panel") && !mode.equals("dead-no-panel")
                && !mode.equals("fresh");
        if (mode.startsWith("live")) Kernel.process = new Child(true);
        if (mode.startsWith("dead")) Kernel.process = new Child(false);
        if (mode.equals("reattach-mac")) c.device = Device.MAC;
        if (mode.equals("reattach-pad")) c.device = Device.PAD;
        Kernel.shuttingDown = mode.equals("shutting-down");
        c.firmware = !mode.equals("missing-firmware");
        VideoDecoderLink existing = null;
        if (mode.startsWith("live") || mode.startsWith("dead") || mode.equals("reattach-video")) {
            existing = new VideoDecoderLink();
            Kernel.video = existing;
        }
        Process original = Kernel.process;
        Kernel.State result = Kernel.invoke(c);
        boolean fresh = mode.startsWith("dead") || mode.equals("fresh");
        Kernel.State expected = fresh ? Kernel.State.FRESH_BOOT :
                Kernel.shuttingDown ? Kernel.State.FAILED :
                !c.firmware ? Kernel.State.NO_FIRMWARE : Kernel.State.RUNNING;
        check(result == expected, mode + ": " + result + " != " + expected);
        check(Kernel.cleanups == (fresh ? 1 : 0), mode + ": cleanup count");
        check(Kernel.generation == (fresh ? 8 : 7), mode + ": boot generation changed");
        check(Kernel.process == original, mode + ": admission replaced process handle");
        if (mode.startsWith("live") || mode.startsWith("dead") ||
                Kernel.shuttingDown || !c.firmware) {
            check(Kernel.probes == 0, mode + ": probed a known launchd or a stopped boot");
        } else check(Kernel.probes == 1, mode + ": missing reattach probe");
        if (existing != null) {
            check(existing.closed == fresh, mode + ": decoder lifetime");
            if (!fresh) check(Kernel.video == existing, mode + ": existing session replaced");
        }
        int reattachments = mode.equals("reattach-phone") ? 1 : 0;
        check(VideoDecoderLink.reattachments == reattachments, mode + ": decoder reattach count");
        if (mode.equals("reattach-mac"))
            check("saved-mac-panel".equals(Kernel.activeMacPanelSpec), mode + ": lost panel geometry");
        System.out.println("launchd recovery: " + mode + " ok");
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
    # Preserve all production admission branches and the generation/cleanup boundary.
    # The remaining setup launches Android native libraries, outside this JVM seam.
    admission = source[start:end] + '        return State.FRESH_BOOT;\n    }\n'
    cases = args.case or CASES
    with tempfile.TemporaryDirectory(prefix='launchd-recovery-') as directory:
        path = Path(directory)
        (path / 'Test.java').write_text(HARNESS.replace('    ADMISSION', admission), encoding='utf-8')
        subprocess.run(['javac', '--release', '8', '-Xlint:all', '-Xlint:-options',
                        '-d', str(path), str(path / 'Test.java')], check=True)
        for case in cases:
            subprocess.run(['java', '-cp', str(path), 'Test', case], check=True, timeout=10)
    print(f'launchd recovery: {len(cases)}/{len(cases)} admission scenarios passed')


if __name__ == '__main__':
    main()
