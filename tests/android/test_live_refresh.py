# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real refresh sender/setter and display callback on Actions CPU runners."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def function(source, signature, indent=""):
    start = source.index(indent + signature)
    return source[start:source.index("\n" + indent + "}", start) + len(indent) + 2]


NATIVE = r"""
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include "kernel/display_link.h"
#define JNIEXPORT
#define JNICALL
typedef void JNIEnv;
typedef void* jclass;
typedef int jint;
typedef float jfloat;
typedef unsigned char jboolean;
static _Atomic float g_display_rate;
static int g_client=-1, g_generation, attempts, stops, error_once, short_send;
static int64_t now=1000000000, last_period;
static pthread_mutex_t g_client_lock=PTHREAD_MUTEX_INITIALIZER;
static void check(int ok, const char* why) {
  if (!ok) { fprintf(stderr, "%s\n", why); _Exit(1); }
}
static int64_t mono_ns(void) { return now; }
static ssize_t qa_send(int fd, const void* data, size_t len, int flags) {
  check(fd == g_client && len == sizeof(struct DisplayPacket), "wrong link or packet size");
  check(flags == (MSG_NOSIGNAL | MSG_DONTWAIT), "refresh send must not block");
  ++attempts;
  if (error_once) { errno=error_once; error_once=0; return -1; }
  if (short_send) return 1;
  check(display_parse_refresh_packet(data, &last_period), "invalid refresh sent");
  return len;
}
static int qa_shutdown(int fd, int how) { (void)fd; (void)how; ++stops; return 0; }
#define send qa_send
#define shutdown qa_shutdown
GLOBALS
FUNCTIONS
static void connect_link(int fd) { __OPEN_LINK__ send_display_refresh(); }
static void disconnect_link(int fd) { __CLOSE_LINK__ }
static void frame(int64_t t0) { int had_frame=1; RECORD }
static void rate(int id, float mode, float live, int cap) {
  Java_dev_idroid_panel_DisplayLink_setDisplayRefreshRate(NULL, NULL, id, mode, live, cap);
}
int main(void) {
  rate(0,120,120,0);
  check(attempts == 0, "disconnected sender wrote a packet");
  connect_link(7);
  check(attempts == 1 && last_period == 8333333, "connect did not publish 120 Hz");
  rate(0,120,60,0);
  check(attempts == 1, "idle LTPO dip changed the accepted rate");
  for(int i=0;i<6;i++) frame(now-(5-i)*8333333LL);
  rate(0,120,60,0);
  check(attempts == 2 && last_period == 16666666, "active-flow cap was lost");
  now+=200000000;
  check(!frames_flowing_locked(now), "stale frames count as active flow");
  rate(0,120,120,0);
  check(last_period == 8333333, "120 Hz recovery was delayed");
  error_once=EAGAIN;
  rate(0,120,60,1);
  check(stops == 0 && g_display_sent_ns == 8333333, "EAGAIN lost retry or closed link");
  send_display_refresh();
  check(last_period == 16666666 && g_display_sent_ns == last_period, "retry did not send cap");
  error_once=EINTR;
  rate(0,120,120,0);
  check(last_period == 8333333 && stops == 0, "EINTR was not retried");
  int before=attempts;
  disconnect_link(7);
  connect_link(8);
  check(attempts == before+1, "reconnect must resend the current rate");
  check(!frames_flowing_locked(now), "reconnect retained frame-flow timestamps");
  rate(2,30,30,0);
  rate(0,120,60,0);
  check(last_period == 8333333, "external rate leaked into idle phone");
  short_send=1;
  before=stops;
  rate(0,120,60,1);
  check(stops == before+1 && g_display_sent_ns == 8333333, "short send accepted as published");
  puts("Native refresh: idle/active, cap/recovery, retry, switch and reconnect passed");
}
"""


JAVA = r"""
class RefreshCallbacks {
    static class android { static class view { static class Display {
        int id, rotation; float rate=120;
        static class Mode {
            int getPhysicalWidth() { return 1080; }
            int getPhysicalHeight() { return 2400; }
            float getRefreshRate() { return 120; }
        }
        int getDisplayId() { return id; }
        int getRotation() { return rotation; }
        Mode getMode() { return new Mode(); }
        float getRefreshRate() { return rate; }
    } } }
    static class DisplayManager {
        interface DisplayListener {
            void onDisplayAdded(int id); void onDisplayRemoved(int id); void onDisplayChanged(int id);
        }
    }
    static class Panel { int layouts; void syncRotation() { layouts++; } }
    static class DisplayLink {
        static int reports; static float rate; static boolean capped;
        static void displayRefreshRate(int id, float mode, float live, boolean cap) {
            reports++; rate=live; capped=cap;
        }
    }
    boolean mac, watch, cap;
    int lastDisplayRotationState;
    Panel panel=new Panel();
    android.view.Display display=new android.view.Display();
    android.view.Display currentDisplay() { return display; }
    boolean isDisplayRateCapped() { return cap; }
    ROTATION
    SYNC
    LISTENER
    static void check(boolean ok, String why) { if (!ok) throw new AssertionError(why); }
    public static void main(String[] args) {
        RefreshCallbacks t=new RefreshCallbacks();
        t.lastDisplayRotationState=displayRotationState(t.display);
        for(float rate : new float[]{120,60,120}) {
            t.display.rate=rate; t.displayListener.onDisplayChanged(0);
        }
        check(t.panel.layouts == 0 && DisplayLink.reports == 3,
              "refresh-only events must not relayout");
        t.displayListener.onDisplayChanged(9);
        check(DisplayLink.reports == 3, "unrelated display changed current target");
        t.display.rotation=1; t.cap=true;
        t.displayListener.onDisplayChanged(0);
        check(t.panel.layouts == 1 && DisplayLink.capped, "rotation or cap was not forwarded");
        t.displayListener.onDisplayChanged(0);
        check(t.panel.layouts == 1, "duplicate rotation replayed");
        t.mac=true; t.display.rotation=2; t.displayListener.onDisplayChanged(0);
        t.mac=false; t.watch=true; t.displayListener.onDisplayChanged(0);
        check(t.panel.layouts == 1 && DisplayLink.reports == 7, "Mac/watch callback routing");
        System.out.println("Real display callback: refresh-only, rotation, external ID and Mac/watch passed");
    }
}
"""


def test_live_refresh():
    native = (ROOT / "app/jni/display.c").read_text()
    main = (ROOT / "app/src/dev/idroid/panel/MainActivity.java").read_text()
    globals_ = native[native.index("enum { kFlowFrames ="):native.index("// True when frames are arriving")]
    functions = "\n".join(function(native, sig) for sig in (
        "static int frames_flowing_locked(", "static void send_display_refresh_locked(",
        "static void send_display_refresh(void)",
        "JNIEXPORT void JNICALL Java_dev_idroid_panel_DisplayLink_setDisplayRefreshRate("))

    def block(marker):
        start = native.index("  pthread_mutex_lock(&g_client_lock);\n  " + marker,
                             native.index("static void serve("))
        end = native.index("  pthread_mutex_unlock(&g_client_lock);", start)
        return native[start:end + len("  pthread_mutex_unlock(&g_client_lock);")]

    record = native[native.index("      if (had_frame) {"):native.index("      send_display_refresh_locked();")]
    c = (NATIVE.replace("GLOBALS", globals_).replace("FUNCTIONS", functions)
         .replace("__OPEN_LINK__", block("g_client = fd;")).replace("__CLOSE_LINK__", block("g_client = -1;"))
         .replace("RECORD", record))
    listener = main.index("    private final DisplayManager.DisplayListener displayListener =")
    java = (JAVA.replace("ROTATION", function(main, "private static int displayRotationState(", "    "))
            .replace("SYNC", function(main, "private void syncDisplayRefreshRate(android.view.Display d)", "    "))
            .replace("LISTENER", main[listener:main.index("\n    };", listener) + 7]))
    with tempfile.TemporaryDirectory() as tmp:
        file = Path(tmp) / "refresh.c"
        binary = Path(tmp) / "refresh"
        for negative in (False, True):
            file.write_text(c.replace("g_display_sent_ns = 0;", ";") if negative else c)
            subprocess.run(["cc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
                            "-I", str(ROOT), str(file), "-o", str(binary)], check=True)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=20)
            if negative:
                assert result.returncode != 0 and "reconnect must resend" in result.stderr, result.stderr
                print("Removed-reset negative control failed at reconnect")
            else:
                assert result.returncode == 0, result.stdout + result.stderr
                print(result.stdout.strip())
        file = Path(tmp) / "RefreshCallbacks.java"
        file.write_text(java)
        subprocess.run(["javac", "--release", "8", "-Xlint:-options", "-d", tmp, str(file)], check=True)
        subprocess.run(["java", "-cp", tmp, "RefreshCallbacks"], check=True, timeout=20)


if __name__ == "__main__":
    test_live_refresh()
