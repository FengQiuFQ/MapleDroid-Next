# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the real touch-entry and MOVE dispatch code on a host JVM, not an Android timing model."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def method(source, signature):
    start = source.index("    " + signature)
    return source[start:source.index("\n    }", start) + 6]


HARNESS = r"""
import java.util.*;
class TouchSamples {
    static void check(boolean ok, String why) { if (!ok) throw new AssertionError(why); }
    static class android { static class os { static class Build {
        static class VERSION { static int SDK_INT = 34; }
    } } }
    static class MotionEvent {
        static final int ACTION_DOWN=0, ACTION_UP=1, ACTION_MOVE=2, ACTION_CANCEL=3,
                ACTION_POINTER_DOWN=5, ACTION_POINTER_UP=6;
        int action, first, last;
        boolean pen;
        MotionEvent(int action, int first, int last, boolean pen) {
            this.action=action; this.first=first; this.last=last; this.pen=pen;
        }
        int getActionMasked() { return action; }
        int getHistorySize() { return last-first; }
        int getPointerCount() { return 2; }
        int getPointerId(int i) { return i; }
        long getEventTimeNanos() { return 100000000L + last * 4000001L; }
        long getEventTime() { return getEventTimeNanos()/1000000; }
        long getHistoricalEventTimeNanos(int h) { return 100000000L+(first+h)*4000001L; }
        long getHistoricalEventTime(int h) { return getHistoricalEventTimeNanos(h)/1000000; }
        float getX(int i) { return 30+i-last*3; }
        float getY(int i) { return 80-i+last*7; }
        float getPressure(int i) { return (i+last+1)/8f; }
        float getHistoricalX(int i, int h) { return 30+i-(first+h)*3; }
        float getHistoricalY(int i, int h) { return 80-i+(first+h)*7; }
        float getHistoricalPressure(int i, int h) { return (i+first+h+1)/8f; }
    }
    static class PanelLink { static final int MOVE=2, STYLUS_MOVE=10; }
    boolean mac, mouseTakes;
    int requests, edges, routed, stylusPointerId=1;
    final boolean[] pressurePen = {false, true};
    final List<String> samples = new ArrayList<>();
    void requestUnbufferedDispatch(MotionEvent e) {
        check(e.action == MotionEvent.ACTION_DOWN, "only DOWN requests dispatch");
        requests++;
    }
    boolean handleMouseEvent(MotionEvent e, int w, int h, boolean hover) {
        check(e.action != MotionEvent.ACTION_DOWN || requests > 0,
              "DOWN must request unbuffered dispatch before routing");
        routed++;
        return mouseTakes;
    }
    int getWidth() { return 100; }
    int getHeight() { return 200; }
    void noteEdge(MotionEvent e) {
        check(e.action != MotionEvent.ACTION_DOWN || requests > 0,
              "DOWN must request unbuffered dispatch before routing");
        edges++;
    }
    boolean isStylus(MotionEvent e, int i) { return e.pen && i == 1; }
    int fingerOf(int id, boolean create) { return id; }
    void send(long at, int f, int phase, float x, float y, float pressure) {
        samples.add(at+":"+f+":"+phase+":"+x+":"+y+":"+pressure);
    }
    void sendStylusSample(long at, int phase, boolean range, boolean touching,
                          MotionEvent e, int i, int h) {
        send(at, i, phase, h<0?e.getX(i):e.getHistoricalX(i,h),
             h<0?e.getY(i):e.getHistoricalY(i,h),
             h<0?e.getPressure(i):e.getHistoricalPressure(i,h));
    }
    TIME_METHODS
    ENTRY_METHOD
    void move(MotionEvent e) {
        onTouchEvent(e);
        switch(e.action) { MOVE_CASE default: throw new AssertionError("not MOVE"); }
    }
    void entries() {
        onTouchEvent(new MotionEvent(0,0,0,false));
        check(requests == 1 && edges == 1, "DOWN must request unbuffered dispatch");
        for(int a : new int[]{2,5,6,1,3}) onTouchEvent(new MotionEvent(a,0,0,false));
        check(requests == 1, "MOVE, UP, CANCEL and extra pointers do not re-request");
        mac=true; mouseTakes=true;
        onTouchEvent(new MotionEvent(0,0,0,false));
        check(requests == 2 && routed == 1, "Mac route keeps DOWN request");
        mac=false;
        onTouchEvent(new MotionEvent(0,0,0,false));
        check(requests == 3, "new gesture after cancellation requests again");
    }
    static void equivalent(boolean pen, int sdk) {
        android.os.Build.VERSION.SDK_INT=sdk;
        TouchSamples batched=new TouchSamples(), split=new TouchSamples();
        batched.move(new MotionEvent(2,0,2,pen));
        for(int i=0;i<3;i++) split.move(new MotionEvent(2,i,i,pen));
        check(batched.samples.size() == 6, "all pointers and history samples survive");
        check(batched.samples.equals(split.samples), "batch/split timestamps, positions and pressure differ");
        check(batched.requests == 0 && split.requests == 0, "moves do not request dispatch");
    }
    public static void main(String[] args) {
        new TouchSamples().entries();
        for(int sdk : new int[]{33,34}) for(boolean pen : new boolean[]{false,true}) equivalent(pen,sdk);
        System.out.println("Touch entry and batch/split finger/stylus samples passed");
    }
}
"""


def test_touch_samples():
    source = (ROOT / "app/src/dev/idroid/panel/PanelView.java").read_text()
    entry = method(source, "public boolean onTouchEvent(")
    entry = entry[:entry.index("        android.graphics.Matrix back = null;")] + "        return true;\n    }"
    touch = method(source, "private boolean touch(")
    move = touch[touch.index("            case MotionEvent.ACTION_MOVE:"):
                 touch.index("            case MotionEvent.ACTION_UP:")]
    code = (HARNESS.replace("ENTRY_METHOD", entry).replace("MOVE_CASE", move)
            .replace("TIME_METHODS", method(source, "private static long timeOf(MotionEvent e)")
                     + method(source, "private static long timeOf(MotionEvent e, int h)")))
    with tempfile.TemporaryDirectory() as tmp:
        file = Path(tmp) / "TouchSamples.java"
        for negative in (False, True):
            variant = code.replace("requestUnbufferedDispatch(e);", ";") if negative else code
            file.write_text(variant)
            subprocess.run(["javac", "--release", "8", "-Xlint:-options", "-d", tmp, str(file)], check=True)
            result = subprocess.run(["java", "-cp", tmp, "TouchSamples"], capture_output=True, text=True, timeout=20)
            if negative:
                assert result.returncode != 0 and "DOWN must request unbuffered dispatch" in result.stderr, result.stderr
                print("Before-change negative control failed at the dispatch assertion")
            else:
                assert result.returncode == 0, result.stdout + result.stderr
                print(result.stdout.strip())


if __name__ == "__main__":
    test_touch_samples()
