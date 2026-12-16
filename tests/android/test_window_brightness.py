# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the real brightness owners, panel callbacks and IDPW decoder on the host JVM.

Android window/sensor services are fixtures; Android source compilation and device
acceptance are separate checks. --unguarded is a failing control, not a product mode.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

PANEL = Path(__file__).resolve().parents[2] / "app/src/dev/idroid/panel"


def method(source, signature):
    start = source.index("    " + signature)
    return source[start:source.index("\n    }", start) + 6]


HARNESS = """
package dev.idroid.panel;
import java.util.*;

class SharedPreferences {
    final Map<String,Object> values = new HashMap<>();
    boolean contains(String key) { return values.containsKey(key); }
    boolean getBoolean(String key, boolean fallback) {
        return contains(key) ? (Boolean) values.get(key) : fallback;
    }
    int getInt(String key, int fallback) { return contains(key) ? (Integer) values.get(key) : fallback; }
}
class WindowManager {
    static class LayoutParams { static final float BRIGHTNESS_OVERRIDE_NONE=-1; float screenBrightness=-1; }
}
class Window {
    WindowManager.LayoutParams attrs = new WindowManager.LayoutParams();
    int writes;
    WindowManager.LayoutParams getAttributes() { return attrs; }
    void setAttributes(WindowManager.LayoutParams p) { attrs=p; writes++; }
}
class Sensor { static final int TYPE_LIGHT=5; }
class SensorEvent { final float[] values; SensorEvent(float value) { values=new float[]{value}; } }
interface SensorEventListener {
    void onSensorChanged(SensorEvent e); void onAccuracyChanged(Sensor s, int accuracy);
}
class SensorManager {
    static final int SENSOR_DELAY_NORMAL=3;
    SensorEventListener current, retired;
    boolean present=true, permitted=true;
    int registrations;
    Sensor getDefaultSensor(int kind) { return present ? new Sensor() : null; }
    boolean registerListener(SensorEventListener l, Sensor s, int delay) {
        if (!permitted) throw new SecurityException();
        current=l; registrations++; return true;
    }
    void unregisterListener(SensorEventListener l) { retired=l; current=null; }
    void sample(float value) { if (current!=null) current.onSensorChanged(new SensorEvent(value)); }
}
enum Device { PHONE, PAD, WATCH, MAC; static Device current(Activity a) { return a.device; } }
class Activity {
    static final int MODE_PRIVATE=0;
    boolean focus=true, pip;
    Device device=Device.PHONE;
    final Window window=new Window();
    final SharedPreferences prefs=new SharedPreferences();
    final SensorManager sensors=new SensorManager();
    SharedPreferences getSharedPreferences(String name, int mode) { return prefs; }
    Window getWindow() { return window; }
    boolean hasWindowFocus() { return focus; }
    boolean isInPictureInPictureMode() { return pip; }
    <T> T getSystemService(Class<T> type) { return type.cast(sensors); }
}
class MainActivity extends Activity {
    boolean resumed=true;
    PanelView panel;
    final WindowBrightness.Ambient ambient=new WindowBrightness.Ambient();
    MAIN_APPLY
}
class PanelLink {
    interface Listener {
        void onConnection(PanelLink source, boolean connected);
        void onBrightness(PanelLink source, int percent);
        void onPower(PanelLink source, boolean on, int hz);
    }
    final Listener listener;
    int power=-1, rate=-1, percent=-1;
    PanelLink(Listener l) { listener=l; }
    void setDisplayQuarterTurns(int q) {}
    void packet(int a, int b, int c) { POWER_PACKET }
}
class SystemClock {
    static long uptimeMillis() { return 0; }
    static long elapsedRealtime() { return 0; }
}
class DisplayLink { static void cursorPos(Object p, int x,int y,int w,int h,int pw,int ph,boolean v) {} }
class PanelView implements PanelLink.Listener {
    final MainActivity owner;
    PanelView(MainActivity a) { owner=a; a.panel=this; }
    Object getContext() { return owner; }
    final Object lock=new Object();
    PanelLink link;
    boolean connected, cursorVisible, mouseHasLast, mouseSplashPress;
    int quarterTurns, stylusPointerId, mouseButtons, readyAtLatest;
    long connectedAt, downSince;
    int guestBrightness=-1;
    final int[] pointerOfFinger=new int[10];
    static class Stats { void connection(long stamp) {} }
    Stats stats;
    static class ReadyRedraw { ReadyRedraw(PanelView p) {} }
    ReadyRedraw readyRedraw;
    boolean up(long t) { return connected; }
    void removeCallbacks(Object o) {}
    void postDelayed(Object o, int delay) {}
    void draw() {} void keepMoving() {} void refreshControls() {}
    final ArrayDeque<Runnable> pending=new ArrayDeque<>();
    void post(Runnable r) { pending.add(r); }
    void drain() { while (!pending.isEmpty()) pending.remove().run(); }
    int powerCalls;
    public void onPower(PanelLink source, boolean on, int hz) { powerCalls++; }
    PANEL_METHODS
}
public class BrightnessTest {
    static int checks;
    static void check(boolean condition, String what) {
        checks++; if (!condition) throw new AssertionError(what);
    }
    static void level(MainActivity a, float want, String what) {
        check(Math.abs(a.window.attrs.screenBrightness-want)<.0001, what);
    }
    public static void main(String[] args) {
        MainActivity a=new MainActivity(); PanelView p=new PanelView(a);
        PanelLink first=new PanelLink(p); p.setLink(first); p.onConnection(first,true); p.drain();
        first.packet(1,120,32769); p.drain();
        level(a,-1,"default off follows system");
        a.prefs.values.put("windowBrightness",54);
        a.applyPanelBrightness(); level(a,.54f,"legacy custom setting");
        a.prefs.values.put(WindowBrightness.GUEST,true);
        a.applyPanelBrightness(); level(a,.5f,"opt-in uses cached valid slider");
        first.packet(1,120,1); p.drain(); level(a,.04f,"zero preserves brightness floor");
        first.packet(1,120,65537); p.drain(); level(a,1,"maximum slider");
        int calls=p.powerCalls, writes=a.window.writes;
        first.packet(1,120,65537); p.drain();
        check(p.powerCalls==calls && a.window.writes==writes,"duplicate packet stays silent");
        first.packet(1,120,16385); p.drain(); level(a,.25f,"brightness-only packet");
        check(p.powerCalls==calls,"brightness packet does not replay power/frame work");
        for (int invalid:new int[]{0,-1,65538,Integer.MAX_VALUE}) {
            first.packet(1,120,invalid); p.drain(); level(a,.54f,"old or malformed reserved word");
        }
        first.packet(1,120,16385); p.drain();
        a.resumed=false; a.applyPanelBrightness(); level(a,-1,"background owner retained");
        first.packet(1,120,32769); p.drain(); level(a,-1,"background packet reclaimed window");
        a.resumed=true; a.pip=true; a.applyPanelBrightness();
        first.packet(1,120,65537); p.drain(); level(a,-1,"PiP packet reclaimed window");
        a.pip=false; a.focus=false; a.applyPanelBrightness(); level(a,-1,"unfocused window");
        a.focus=true; a.applyPanelBrightness(); level(a,1,"foreground restored");
        for (Device device:new Device[]{Device.PAD,Device.WATCH,Device.MAC}) {
            a.device=device; a.applyPanelBrightness(); level(a,.54f,"non-phone guest opt-in ignored");
        }
        a.device=Device.PHONE;
        a.prefs.values.put(WindowBrightness.AMBIENT,true); a.applyPanelBrightness();
        a.sensors.sample(0); level(a,.08f,"ambient still owns window");
        int registrations=a.sensors.registrations;
        first.packet(1,120,32769); p.drain(); level(a,.08f,"guest displaced ambient");
        check(a.sensors.registrations==registrations,"duplicate sensor registration");
        a.prefs.values.put(WindowBrightness.AMBIENT,false); a.applyPanelBrightness();
        level(a,.5f,"guest resumes only after ambient disabled");
        a.sensors.retired.onSensorChanged(new SensorEvent(10000));
        level(a,.5f,"queued retired light sample");
        a.prefs.values.put(WindowBrightness.AMBIENT,true); a.sensors.present=false;
        a.applyPanelBrightness(); level(a,.54f,"absent light sensor preserves fallback");
        a.sensors.present=true; a.sensors.permitted=false;
        a.applyPanelBrightness(); level(a,.54f,"sensor denial preserves fallback");
        a.prefs.values.put(WindowBrightness.AMBIENT,false);
        first.packet(1,120,65537); // Leave the refresh queued across disconnect/reconnect.
        p.onConnection(first,false); p.onConnection(first,true); p.drain();
        level(a,.54f,"old connection value survived reconnect");
        first.packet(1,120,32769); p.drain(); level(a,.5f,"new connection publishes");
        PanelLink second=new PanelLink(p); p.setLink(second); p.onConnection(second,true);
        p.onBrightness(first,90); p.onConnection(first,false); p.drain();
        level(a,.54f,"retired source affected new connection");
        second.packet(1,120,16385); p.drain(); level(a,.25f,"replacement connection");
        p.onConnection(second,false); p.onBrightness(second,90); p.drain();
        level(a,.54f,"disconnected packet accepted");
        a.prefs.values.put("windowBrightnessFollowSystem",true);
        a.applyPanelBrightness(); level(a,-1,"system fallback restored");
        a.prefs.values.put("windowBrightnessFollowSystem",false);
        a.prefs.values.put(WindowBrightness.GUEST,false); p.onConnection(second,true);
        second.packet(1,120,65537); p.drain(); level(a,.54f,"disabled guest keeps saved custom");
        check((Integer)a.prefs.values.get("windowBrightness")==54,"guest changed saved custom");
        System.out.println("brightness callbacks: "+checks+" checks passed");
    }
}
"""


def test_window_brightness():
    main = (PANEL / "MainActivity.java").read_text()
    view = (PANEL / "PanelView.java").read_text()
    link = (PANEL / "PanelLink.java").read_text()
    window = (PANEL / "WindowBrightness.java").read_text()
    for signature in ("protected void onResume()", "protected void onPause()",
                      "public void onWindowFocusChanged(boolean hasFocus)",
                      "public void onPictureInPictureModeChanged(boolean small, android.content.res.Configuration config)"):
        assert "applyPanelBrightness();" in method(main, signature), signature
    pause = method(main, "protected void onPause()")
    assert pause.index("resumed = false;") < pause.index("applyPanelBrightness();")
    assert "Settings.System.put" not in window and "Settings.Global.put" not in window
    methods = "\n".join(method(view, s) for s in (
        "void setLink(PanelLink link)", "void applyBrightness(Activity a)",
        "public void onBrightness(PanelLink source, int percent)", "private void refreshBrightness()",
        "public void onConnection(PanelLink source, boolean isConnected)"))
    # The namespace-qualified clock in the full connection callback is the same fixture clock.
    methods = methods.replace("android.os.SystemClock.", "SystemClock.")
    dispatch = link.split("if (magic == POWER) {", 1)[1].split("} else if (magic == SENSOR_RATE)", 1)[0]
    apply = method(main, "void applyPanelBrightness()")
    if "--unguarded" in sys.argv:
        guard = "if (!resumed || !hasWindowFocus() || isInPictureInPictureMode())"
        assert guard in apply
        apply = apply.replace(guard, "if (false)", 1)
    harness = HARNESS.replace("MAIN_APPLY", apply).replace("PANEL_METHODS", methods).replace("POWER_PACKET", dispatch)
    owners = "package dev.idroid.panel;\n" + window[window.index("final class WindowBrightness {"):window.index("    static Switch controls(")] + "}\n"
    with tempfile.TemporaryDirectory(prefix="brightness-") as tmp:
        root = Path(tmp)
        (root / "BrightnessTest.java").write_text(harness)
        (root / "WindowBrightness.java").write_text(owners)
        subprocess.run(["javac", "--release", "8", "-Xlint:-options", "-d", tmp,
                        str(root / "BrightnessTest.java"), str(root / "WindowBrightness.java"),
                        str(PANEL / "AmbientLevel.java")], check=True, timeout=30)
        subprocess.run(["java", "-cp", tmp, "dev.idroid.panel.BrightnessTest"], check=True, timeout=20)


if __name__ == "__main__":
    test_window_brightness()
