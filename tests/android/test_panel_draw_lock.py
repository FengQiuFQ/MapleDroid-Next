# SPDX-License-Identifier: GPL-3.0-or-later
"""Run PanelView.draw with a SurfaceHolder that can stall either buffer operation."""
from pathlib import Path
import subprocess
import tempfile

VIEW = Path(__file__).resolve().parents[2] / "app/src/dev/idroid/panel/PanelView.java"

HARNESS = """
import java.util.concurrent.*;

class PanelDrawTest {
    final Object lock = new Object(), drawLock = new Object();
    final CountDownLatch stalled = new CountDownLatch(1), resume = new CountDownLatch(1);
    final SurfaceHolder holder = new SurfaceHolder();
    SurfaceHolder externalHolder;
    boolean surfaceReady = true, trackpadDrawn, orientationSynced, failed, stallPost, failPaint;
    Object orientationResync, stats, orientationSyncedBoot, frame = new Object();
    int posts, paints;
    static class DisplayLink {
        static boolean onScreen(Object v) { return false; }
        static void alpha(Object v, float a) {}
    }
    static class SystemClock { static long uptimeMillis() { return 0; } }
    class Canvas {}
    class SurfaceHolder {
        void pause() {
            stalled.countDown();
            try { if (!resume.await(5, TimeUnit.SECONDS)) throw new AssertionError("timeout"); }
            catch (InterruptedException e) { throw new AssertionError(e); }
        }
        Canvas lockHardwareCanvas() {
            if (!Thread.holdsLock(drawLock)) throw new AssertionError("unordered draw");
            if (!stallPost) pause();
            return new Canvas();
        }
        void unlockCanvasAndPost(Canvas c) {
            if (!Thread.holdsLock(drawLock)) throw new AssertionError("unordered post");
            if (stallPost) pause();
            posts++;
        }
    }
    SurfaceHolder getHolder() { return holder; }
    void layoutByFrameSize() {}
    float shown(long now) { return 1; }
    void removeCallbacks(Object o) {}
    void postDelayed(Object o, int ms) {}
    void refreshControls() {}
    boolean drawTrackpad() { return false; }
    void paint() {
        if (!Thread.holdsLock(lock)) throw new AssertionError("unprotected frame");
        paints++;
        if (failPaint) throw new IllegalStateException("paint");
    }
    DRAW_METHOD
    void check(boolean post, boolean fail) throws Exception {
        stallPost = post;
        failPaint = fail;
        ExecutorService pool = Executors.newFixedThreadPool(2);
        try {
            Future<?> drawTask = pool.submit(() -> {
                try { draw(); if (fail) throw new AssertionError("missing paint exception"); }
                catch (IllegalStateException e) { if (!fail) throw e; }
            });
            if (!stalled.await(3, TimeUnit.SECONDS)) throw new AssertionError("no buffer wait");
            Future<?> input = pool.submit(() -> { synchronized (lock) { /* touch state */ } });
            try { input.get(1, TimeUnit.SECONDS); }
            catch (TimeoutException e) { throw new AssertionError(post ? "post blocks input" : "acquire blocks input"); }
            resume.countDown();
            drawTask.get(3, TimeUnit.SECONDS);
            if (paints != 1 || posts != 1) throw new AssertionError("unbalanced canvas");
        } finally {
            resume.countDown();
            pool.shutdownNow();
        }
    }
    public static void main(String[] args) throws Exception {
        for (boolean post : new boolean[]{false, true})
            for (boolean fail : new boolean[]{false, true}) new PanelDrawTest().check(post, fail);
        System.out.println("Panel draw: input proceeds during acquire/post, even on paint failure");
    }
}
"""


def test_draw_lock():
    text = VIEW.read_text()
    draw = text[text.index("    private void draw() {"):text.index("    private boolean drawTrackpad()")]
    # Substitute only the Android paint commands, preserving the real lock and finally scopes.
    draw = draw[:draw.index("c.drawColor(Color.BLACK);")] + "paint();" + draw[draw.index("c.restore();") + len("c.restore();"):]
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "PanelDrawTest.java"
        source.write_text(HARNESS.replace("DRAW_METHOD", draw))
        subprocess.run(["javac", "--release", "8", "-Xlint:-options", str(source)], check=True)
        subprocess.run(["java", "-cp", tmp, "PanelDrawTest"], check=True, timeout=20)


if __name__ == "__main__":
    test_draw_lock()
