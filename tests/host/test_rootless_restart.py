# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only real session/claim IO and the exact Kernel restart admission."""
import argparse
import os
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    output = parser.parse_args().output.resolve()
    assert os.environ.get('GITHUB_ACTIONS') == 'true'
    output.mkdir(parents=True, exist_ok=True)
    panel = Path('app/src/dev/idroid/panel')
    source = (panel / 'Kernel.java').read_text()
    begin = source.index('    static synchronized boolean restartPhone(Context c, String session) {')
    end = source.index('\n    /**', begin)
    method = source[begin:end]
    for variant in ('candidate', 'session', 'claim', 'lease'):
        folder = output / variant
        folder.mkdir()
        actual = method
        claim = (panel / 'RootlessRestart.java').read_text()
        if variant == 'session':
            old = '                    if (!RootlessRestart.current(new File(home(c), "root/private/var/idroid"), session)) return;'
            assert actual.count(old) == 1
            actual = actual.replace(old, '                    RootlessRestart.current(new File(home(c), "root/private/var/idroid"), session);')
        elif variant == 'lease':
            old = '        new InstallJobs(home(c)).whileGuestIdle(() -> {'
            assert actual.count(old) == 1
            actual = actual.replace(old, '        ((Runnable) () -> {').replace('        });', '        }).run();')
        elif variant == 'claim':
            old = '        return current(dir, session) ? session : null;'
            assert claim.count(old) == 1
            claim = claim.replace(old, '        Files.delete(new File(dir, CLAIM).toPath());\n        return session;')
        java = folder / 'Kernel.java'
        java.write_text('''// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;
import java.io.File;
import java.io.IOException;
final class Context { final File home; Context(File home) { this.home=home; } }
final class Device { static final Device PHONE=new Device(); static Device current(Context c) { return PHONE; } }
final class Log { static void w(String tag, String message, Exception e) { } }
final class Installer { static boolean pending; static boolean busy() { return pending; } }
final class Kernel {
 static final String TAG="fixture";
 static boolean shuttingDown;
 static final Object bootLock=new Object();
 static int generation, restarts;
 static boolean hasFirmware(Context c) { return true; }
 static File home(Context c) { return c.home; }
 static void restartPhone(Context c) {
   ++restarts;
   try { RootlessRestart.newBoot(new File(c.home,"root/private/var/idroid")); }
   catch (IOException e) { throw new AssertionError(e); }
 }
''' + actual + '\n}\n')
        (folder / 'RootlessRestart.java').write_text(claim)
        compile_result = subprocess.run(['javac', '--release', '8', '-d', str(folder), str(java),
            str(folder / 'RootlessRestart.java'), 'tests/host/RootlessRestartTest.java', str(panel / 'InstallJobs.java')], capture_output=True, text=True)
        (folder / 'compile.log').write_text(compile_result.stdout + compile_result.stderr)
        assert compile_result.returncode == 0, compile_result.stderr
        result = subprocess.run(['java', '-ea', '-cp', str(folder), 'dev.idroid.panel.RootlessRestartTest',
                                 str(folder / 'home')], capture_output=True, text=True, timeout=30)
        log = result.stdout + result.stderr
        (folder / 'restart.log').write_text(log)
        print(variant, result.returncode, log, flush=True)
        if variant == 'candidate':
            assert result.returncode == 0
        else:
            exact = {'session': 'old delayed request cannot stop a replacement guest', 'claim': 'accepted request remains durable until its boot ends', 'lease': 'package restart retains its claim while another installer holds the lease'}[variant]
            assert result.returncode != 0 and 'AssertionError: ' + exact in log


if __name__ == '__main__':
    main()
