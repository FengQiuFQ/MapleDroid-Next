# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the Android callbacks with synthetic gravity and pointer sequences on the host JVM."""
from pathlib import Path
import subprocess
import tempfile

PANEL = Path(__file__).resolve().parents[2] / "app/src/dev/idroid/panel"


def method(source, signature):
    start = source.index("    " + signature)
    return source[start:source.index("\n    }", start) + 6]


HARNESS = """
package dev.idroid.panel;

class MotionSensors {
    static void check(boolean ok, String step) {
        if (!ok) throw new AssertionError(step);
    }
    static final int ORIENTATION = 5;
    static final float G = 1f;
    int[] micros = {0, 0, 0, 0, 0, 1};
    int held, flatOrientation, cachedPortraitRotation, displayOrientation = 1;
    boolean reportOrientation;
    static class SystemClock { static long elapsedRealtimeNanos() { return System.nanoTime(); } }
    static class SensorEvent { float[] values; long timestamp; }
    static class Sensor {}
    interface SensorEventListener {
        void onSensorChanged(SensorEvent event);
        void onAccuracyChanged(Sensor sensor, int accuracy);
    }
    MotionSensors link = this;
    int reports, last;
    void sensor(long t, int kind, int value, int y, int cached) {
        reports++;
        last = value;
    }
    ORIENTATION_METHODS

    void gravity(float y, float z) {
        SensorEvent e = new SensorEvent();
        e.values = new float[]{0, y, z};
        orientation.onSensorChanged(e);
    }
    void turn(int q, int expected, int sign) {
        gravity(0, sign);
        check(last == (sign > 0 ? 5 : 6), "initial flat");
        setDisplayQuarterTurns(q);
        check(last == expected, "display turn");
        int count = reports;
        setDisplayQuarterTurns(q);
        gravity(0, sign);
        check(reports == count, "duplicate layout or stable gravity replayed");
        reportOrientation = true;
        gravity(0, sign);
        check(reports == count + 1 && last == expected, "first touch after turn");
        gravity(0, -sign);
        check(last == (sign > 0 ? 6 : 5), "real flat change");
        gravity(1, 0);
        check(last == expected, "upright again");
    }

    static class MotionEvent {
        static final int ACTION_DOWN=0, ACTION_UP=1, ACTION_MOVE=2, ACTION_CANCEL=3,
                ACTION_POINTER_DOWN=5, ACTION_POINTER_UP=6, TOOL_TYPE_FINGER=1;
        int action, tool = TOOL_TYPE_FINGER;
        float mid, span;
        int getActionMasked() { return action; }
        int getPointerCount() { return 2; }
        int getToolType(int i) { return i == 0 ? tool : TOOL_TYPE_FINGER; }
        float getX(int i) { return mid + (i == 0 ? -span : span) / 2; }
        float getY(int i) { return mid; }
    }
    final Object lock = new Object();
    final MotionSensors screen = this;
    float left, top, size = 100;
    int getWidth() { return 100; }
    int getHeight() { return 100; }
    float width() { return size; }
    float height() { return size; }
    boolean isEmpty() { return false; }
    void draw() {}
    int cancels;
    void cancelTouches() { cancels++; }
    void layoutScreen(int w, int h) {
        size = w * zoom;
        left = Math.max(w - size, Math.min(0, w / 2f - zoomX * size));
        top = Math.max(h - size, Math.min(0, h / 2f - zoomY * size));
    }
    ZOOM_FIELDS
    ZOOM_METHOD

    MotionEvent e = new MotionEvent();
    void move(float mid, float span) {
        e.action = MotionEvent.ACTION_MOVE;
        e.mid = mid;
        e.span = span;
        check(zoomTouch(e), "panel lost pinch");
    }
    void pinch() {
        e.action = MotionEvent.ACTION_POINTER_DOWN;
        zoomTakes = false;
        check(!zoomTouch(e), "iPadOS pinch");
        zoomTakes = true;
        e.tool = 2;
        check(!zoomTouch(e) && cancels == 0, "pen with finger");
        e.tool = MotionEvent.TOOL_TYPE_FINGER;
        check(zoomTouch(e) && cancels == 1, "handoff first contact");
        move(30, 20);
        move(30, 40);
        check(zoom == 2 && Math.abs(left + 30) < 0.001f, "anchor during zoom");
        move(80, 40);
        check(left == 0 && top == 0, "edge");
        move(79, 40);
        check(Math.abs(left + 1) < 0.001f && Math.abs(top + 1) < 0.001f, "first pixel back");
        move(50, 100);
        check(zoom == 4, "maximum");
        move(50, 20);
        move(50, 10);
        check(zoom == 1 && zoomX == .5f && zoomY == .5f && cancels == 2, "reset once");
        zoomTakes = false;
        e.action = MotionEvent.ACTION_UP;
        check(zoomTouch(e) && !zooming, "finish owned gesture");
        e.action = MotionEvent.ACTION_POINTER_DOWN;
        check(!zoomTouch(e), "next pinch belongs to iPadOS");
    }
    static class PanelView { static final String PAD_ZOOM = "pad_zoom_panel"; }
    MotionSensors panelPrefs = this;
    Boolean padZoomShown;
    int renders;
    boolean getBoolean(String key, boolean fallback) {
        check(key.equals(PanelView.PAD_ZOOM) && fallback, "zoom preference");
        return zoomTakes;
    }
    void render() { renders++; padZoomShown = zoomTakes; }
    SETTINGS_REFRESH

    void settings() {
        padZoomShown = true;
        refreshPadZoomIfVisible();
        check(renders == 0, "unchanged switch");
        zoomTakes = false;
        refreshPadZoomIfVisible();
        refreshPadZoomIfVisible();
        check(renders == 1 && !padZoomShown, "refresh changed switch once");
        padZoomShown = null;
        zoomTakes = true;
        refreshPadZoomIfVisible();
        check(renders == 1, "other settings page");
    }
    public static void main(String[] args) {
        for (int sign : new int[]{1, -1}) {
            new MotionSensors().turn(1, 3, sign);
            new MotionSensors().turn(2, 2, sign);
            new MotionSensors().turn(3, 4, sign);
        }
        new MotionSensors().pinch();
        new MotionSensors().settings();
        System.out.println("Flat turns, first touch, iPad pinch routing and edge reversal passed");
    }
}
"""


def test_panel_input():
    motion = (PANEL / "MotionSensors.java").read_text()
    view = (PANEL / "PanelView.java").read_text()
    settings = (PANEL / "SettingsActivity.java").read_text()
    listener = motion.index("    private final SensorEventListener orientation =")
    methods = (method(motion, "private int effectiveOrientation()")
               + method(motion, "synchronized void setDisplayQuarterTurns(")
               + motion[listener:motion.index("\n    };", listener) + 7])
    fields = view[view.index("    private static final float ZOOM_MOST"):view.index("    private Runnable onLayout;")]
    source = (HARNESS.replace("ORIENTATION_METHODS", methods).replace("ZOOM_FIELDS", fields)
              .replace("SETTINGS_REFRESH", method(settings, "private void refreshPadZoomIfVisible("))
              .replace("ZOOM_METHOD", method(view, "private boolean zoomTouch(")))
    with tempfile.TemporaryDirectory() as tmp:
        test = Path(tmp) / "MotionSensors.java"
        test.write_text(source)
        subprocess.run(["javac", "--release", "8", "-Xlint:-options", "-d", tmp,
                        str(PANEL / "MotionAxes.java"), str(test)], check=True)
        subprocess.run(["java", "-cp", tmp, "dev.idroid.panel.MotionSensors"], check=True, timeout=20)


if __name__ == "__main__":
    test_panel_input()
