# SPDX-License-Identifier: GPL-3.0-or-later
"""Force boot-result/service interleavings using the production activity blocks."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CASES = ('late-failure', 'late-success', 'same-boot')
HARNESS = r'''
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

class Context {
    final Kernel.State state;
    final boolean fresh, pause;
    final CountDownLatch admitted = new CountDownLatch(1), proceed = new CountDownLatch(1);
    Context(Kernel.State state, boolean fresh, boolean pause) {
        this.state = state; this.fresh = fresh; this.pause = pause;
    }
}
class BackgroundService {
    static boolean running;
    static void start(Context c) { running = true; }
    static void stop() { running = false; }
}
class Kernel {
    enum State { RUNNING, FAILED }
    static int generation = 7;
    static final Object bootLock = new Object();
    static int generation() { return generation; }
    static synchronized State boot(Context c) {
        synchronized (bootLock) { if (c.fresh) ++generation; }
        return c.state;
    }
    REPORT
}
public class Test {
    static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }
    static void worker(Context app) {
        ADMISSION
        if (app.pause) {
            app.admitted.countDown();
            try {
                if (!app.proceed.await(3, TimeUnit.SECONDS)) throw new AssertionError("boot gate timeout");
            } catch (InterruptedException e) { throw new AssertionError(e); }
        }
        SERVICE
    }
    public static void main(String[] args) throws Exception {
        Thread.setDefaultUncaughtExceptionHandler((t, e) -> { e.printStackTrace(); System.exit(1); });
        String mode = args[0];
        boolean firstRuns = !mode.equals("late-failure");
        boolean secondRuns = !mode.equals("late-success");
        Context first = new Context(firstRuns ? Kernel.State.RUNNING : Kernel.State.FAILED, true, true);
        Context second = new Context(secondRuns ? Kernel.State.RUNNING : Kernel.State.FAILED,
                                    !mode.equals("same-boot"), false);
        Thread old = new Thread(() -> worker(first), "old-boot-worker");
        old.start();
        check(first.admitted.await(3, TimeUnit.SECONDS), "old worker not admitted");
        worker(second);
        check(BackgroundService.running == secondRuns, "new attempt did not set keepalive");
        first.proceed.countDown();
        old.join(3000);
        check(!old.isAlive(), "old worker did not finish");
        check(BackgroundService.running == secondRuns, mode + ": retired attempt changed keepalive");
        System.out.println("boot service: " + mode + " ok");
    }
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--activity', type=Path, default=ROOT / 'app/src/dev/idroid/panel/MainActivity.java')
    parser.add_argument('--kernel', type=Path, default=ROOT / 'app/src/dev/idroid/panel/Kernel.java')
    parser.add_argument('--case', choices=CASES, action='append')
    args = parser.parse_args()
    activity, kernel = args.activity.read_text(encoding='utf-8'), args.kernel.read_text(encoding='utf-8')
    admission_start = ('            final Kernel.State state;' if '            final Kernel.State state;' in activity
                       else '            Kernel.State state = Kernel.boot(app);')
    start = activity.index(admission_start)
    admission = activity[start:activity.index('            // A reconnect', start)]
    service_start = ('            Kernel.report(bootAttempt, () -> {' if 'Kernel.report(bootAttempt,' in activity
                     else '            if (state == Kernel.State.RUNNING) BackgroundService.start(app);')
    start = activity.index(service_start)
    service = activity[start:activity.index('            if (state == Kernel.State.RUNNING && Kernel.started()) watchBoot(app);', start)]
    start = kernel.index('    static void report(int boot, Runnable report) {')
    report = kernel[start:kernel.index('    /**', start)]
    harness = HARNESS.replace('    REPORT', report).replace('        ADMISSION', admission).replace('        SERVICE', service)
    cases = args.case or CASES
    with tempfile.TemporaryDirectory(prefix='boot-service-') as directory:
        path = Path(directory)
        source = path / 'Test.java'
        source.write_text(harness, encoding='utf-8')
        subprocess.run(['javac', '--release', '8', '-Xlint:all', '-Xlint:-options', '-d', str(path), str(source)], check=True)
        for case in cases:
            subprocess.run(['java', '-cp', str(path), 'Test', case], check=True, timeout=10)
    print(f'boot service: {len(cases)}/{len(cases)} forced interleavings passed')


if __name__ == '__main__':
    main()
