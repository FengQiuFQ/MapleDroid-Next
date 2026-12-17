# SPDX-License-Identifier: GPL-3.0-or-later
"""Check that the cleanup probe never enters the blocking socket fallback."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HARNESS = r'''
import java.io.*;
import java.nio.file.Files;
class DisplayLink {
    static boolean LOADED, answer;
    static int probes;
    static boolean listening(String path) { ++probes; return answer; }
}
class HostSocket implements AutoCloseable {
    static HostSocket connect(File path) throws IOException {
        throw new AssertionError("blocking recovery connect");
    }
    public void close() throws IOException {}
}
public class Test {
    PROBE
    static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }
    public static void main(String[] args) throws Exception {
        File dir = Files.createTempDirectory("recovery-probe-").toFile();
        File path = new File(dir, "endpoint");
        try {
            DisplayLink.LOADED = false;
            check(!recoveryEndpointBusy(path), "missing endpoint should be free");
            check(path.createNewFile(), "create fixture");
            check(recoveryEndpointBusy(path), "without native probe preserve occupied path");
            check(DisplayLink.probes == 0, "unloaded JNI must not run");
            DisplayLink.LOADED = true;
            check(!recoveryEndpointBusy(path), "native probe confirms stale endpoint");
            DisplayLink.answer = true;
            check(recoveryEndpointBusy(path), "native full/backlogged endpoint is busy");
            check(DisplayLink.probes == 2, "native probe count");
            System.out.println("recovery probe: absent, unknown, stale and busy endpoints passed");
        } finally { path.delete(); dir.delete(); }
    }
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=ROOT / 'app/src/dev/idroid/panel/Kernel.java')
    args = parser.parse_args()
    source = args.source.read_text(encoding='utf-8')
    name = 'recoveryEndpointBusy' if 'private static boolean recoveryEndpointBusy(' in source else 'socketAnswers'
    start = source.index('    private static boolean ' + name + '(')
    end = source.index('\n    }', start) + len('\n    }')
    helper = source[start:end].replace('socketAnswers', 'recoveryEndpointBusy')
    with tempfile.TemporaryDirectory(prefix='recovery-probe-') as directory:
        path = Path(directory)
        java = path / 'Test.java'
        java.write_text(HARNESS.replace('    PROBE', helper), encoding='utf-8')
        subprocess.run(['javac', '--release', '8', '-d', str(path), str(java)], check=True)
        subprocess.run(['java', '-cp', str(path), 'Test'], check=True, timeout=10)


if __name__ == '__main__':
    main()
