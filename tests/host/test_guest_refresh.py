#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only regression of boot selection and real registry publication."""
from pathlib import Path
import argparse
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def block(source, signature):
    start = source.index(signature)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


NATIVE = r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "kernel/commpage.h"
namespace commpage = idroid::commpage;
namespace hostlink { int g_refresh_hz = 60; }
namespace identity {
bool mac() { return false; }
}
uint32_t g_panel_width = 0, g_panel_height = 0;
constexpr uint32_t kPanelWidth = 1170, kPanelHeight = 2532, kPanelPpi = 460;
__VALUES__
struct Node { std::string cls; Value props; };
std::vector<Node> g_nodes;
__FUNCTIONS__
void check(bool ok, const char* reason) {
  if (!ok) { fprintf(stderr, "%s\n", reason); exit(1); }
}
uint64_t number(const Value& dict, const char* key) {
  const Value* v = dict.get(key);
  check(v && v->t == Value::kNumber && v->bits == 64, "refresh field must be a 64-bit integer");
  return v->num;
}
void registry() {
  for (int hz : {30, 60, 90, 120, 144, 240}) {
    hostlink::g_refresh_hz = hz;
    Node phone{"IOMobileFramebufferShim", {}}, mac = phone, other{"OtherDisplay", {}};
    Value timings, elem, axis;
    timings.t = Value::kArray;
    set_prop(axis, "Active", make_num(1170, 32));
    set_prop(elem, "HorizontalAttributes", axis);
    set_prop(elem, "VerticalAttributes", axis);
    timings.arr.push_back(elem);
    set_prop(mac.props, "TimingElements", timings);
    g_nodes = {phone, mac, other};
    sync_display_timing();
    for (unsigned i : {0u, 1u}) {
      const Value* rate = g_nodes[i].props.get("IOMFBDisplayRefresh");
      check(rate && rate->t == Value::kDict, "refresh dictionary missing from the phone framebuffer");
      check(rate->dict.size() == 6, "refresh dictionary shape");
      const uint64_t fixed = number(*rate, "displayMinRefreshInterval");
      const uint64_t ticks = number(*rate, "displayMinRefreshIntervalMachTime");
      check(fixed == (uint64_t{1} << 32) / hz, "refresh seconds must be 32.32, not nanoseconds");
      check(ticks == idroid::commpage::kFrequency / hz, "refresh ticks must use the guest clock, not Android ns");
      check(number(*rate, "displayMaxRefreshInterval") == fixed &&
            number(*rate, "displayMaxRefreshIntervalMachTime") == ticks,
            "fixed session must not claim an unsupported adaptive range");
      check(!number(*rate, "displayRefreshStep") && !number(*rate, "displayRefreshStepMachTime"),
            "fixed session must not invent refresh steps");
    }
    check(!g_nodes[2].props.get("IOMFBDisplayRefresh"), "unrelated service changed");
    const Value& attrs = *g_nodes[1].props.get("TimingElements")->arr[0].get("VerticalAttributes");
    check(attrs.get("PreciseSyncRate")->num == (uint64_t(hz) << 16), "existing mode timing lost");
    check(!g_nodes[0].props.get("TimingElements"), "phone must not invent a timing mode");
  }
  // A second boot/process must replace the old rate rather than retain a 60 Hz answer.
  hostlink::g_refresh_hz = 60; sync_display_timing();
  hostlink::g_refresh_hz = 120; sync_display_timing();
  check(number(*g_nodes[0].props.get("IOMFBDisplayRefresh"), "displayMinRefreshIntervalMachTime") == 200000,
        "reused registry retained 60 Hz");
  hostlink::g_refresh_hz = 0;
  g_nodes = {{"IOMobileFramebufferShim", {}}};
  sync_display_timing();
  check(!g_nodes[0].props.get("IOMFBDisplayRefresh"), "unknown rate advertised a capability");
  puts("registry: phone without timings, Mac timing, 30/60/90/120/144/240 Hz and guest tick units passed");
}
int main() { registry(); }
'''

JAVA = r'''
import java.io.File;
import java.util.*;
public class GuestRefresh {
    static class android { static class content {
        interface SharedPreferences { String getString(String k, String v); boolean getBoolean(String k, boolean v); boolean contains(String k); Editor edit(); }
        interface Editor { Editor putString(String k, String v); void apply(); }
    } }
    static class Prefs implements android.content.SharedPreferences, android.content.Editor {
        String saved; Boolean legacy;
        public String getString(String k, String v) { return saved == null ? v : saved; }
        public boolean getBoolean(String k, boolean v) { return legacy == null ? v : legacy; }
        public boolean contains(String k) { return legacy != null; }
        public android.content.Editor edit() { return this; }
        public android.content.Editor putString(String k, String v) { saved = v; return this; }
        public void apply() {}
    }
    static class Context {
        static final int MODE_PRIVATE = 0;
        final Prefs prefs = new Prefs();
        Display display; float peak; boolean external, mac;
        android.content.SharedPreferences getSharedPreferences(String k, int mode) { return prefs; }
        DisplayManager getSystemService(Class<DisplayManager> c) { return new DisplayManager(display); }
        Context getContentResolver() { return this; }
    }
    static class R { static class string {
        static final int settings_refresh_auto=0, settings_refresh_auto_detail=0, settings_refresh_120=0,
            settings_refresh_120_detail=0, settings_refresh_60=0, settings_refresh_60_detail=0,
            settings_refresh_30=0, settings_refresh_30_detail=0;
    } }
    enum Device { PHONE, MAC; static Device current(Context c) { return c.mac ? MAC : PHONE; } }
    static class MacExternalDisplay { static Display pickDisplay(Context c) { return c.external ? c.display : null; } }
    static class DisplayManager {
        final Display d; DisplayManager(Display d) { this.d=d; } Display getDisplay(int id) { return d; }
    }
    static class Display {
        static final int DEFAULT_DISPLAY = 0;
        static class Mode {
            final int w, h; final float hz;
            Mode(int w, int h, float hz) { this.w=w; this.h=h; this.hz=hz; }
            int getPhysicalWidth() { return w; } int getPhysicalHeight() { return h; } float getRefreshRate() { return hz; }
        }
        Mode active; Mode[] modes;
        Mode getMode() { return active; } Mode[] getSupportedModes() { return modes; }
    }
    static class Settings { static class System {
        static float getFloat(Context c, String key, float fallback) { return c.peak; }
    } }
    static List<String> serviceOptions(File home, boolean a, boolean b) { return new ArrayList<>(); }
    __ENUM__
    __ALLOWED__
    __OPTIONS__
    __LIMITED__
    static class Gpu { static int limitedRate(Context c) { return GuestRefresh.limitedRate(c); } }
    static void check(boolean ok, String why) { if (!ok) throw new AssertionError(why); }
    static int bootRate(Context c, boolean small) {
        List<String> args = options(c, new File("unused"), small, false);
        int i=args.indexOf("--refresh"); return i < 0 ? 0 : Integer.parseInt(args.get(i+1));
    }
    static int launchRate(Context c, List<String> gpu) {
        List<String> cmd = new ArrayList<>(gpu);
        __CPU_DISPLAY__
        __CPU_OPTIONS__
        int i=cmd.indexOf("--refresh"); return i < 0 ? 0 : Integer.parseInt(cmd.get(i+1));
    }
    static void cpuChecks() {
        Context c=new Context(); c.display=new Display();
        c.display.active=new Display.Mode(1440,3168,120);
        c.display.modes=new Display.Mode[]{c.display.active};
        List<String> cpu=Collections.emptyList();
        check(launchRate(c,cpu)==120,"CPU launch omitted selected 120 Hz at equal panel rate");
        for (int hz : new int[]{30,60,90,120,144}) {
            c.display.active=new Display.Mode(1440,3168,hz);
            c.display.modes=new Display.Mode[]{c.display.active};
            for (String choice : new String[]{null,"HZ120","HZ60","HZ30"}) {
                c.prefs.saved=choice;
                int limit=choice==null || choice.equals("HZ120") ? 120 : choice.equals("HZ60") ? 60 : 30;
                check(launchRate(c,cpu)==Math.min(hz,limit),"CPU launch lost a selected or hardware-bounded rate");
            }
        }
        c.prefs.saved="AUTO"; check(launchRate(c,cpu)==0,"CPU Auto no longer keeps its existing default");
        c.prefs.saved=null; c.prefs.legacy=false;
        check(launchRate(c,cpu)==0,"legacy uncapped CPU choice changed");
        c.prefs.legacy=true; check(launchRate(c,cpu)==60,"legacy capped CPU choice changed");
        c.prefs.legacy=null;
        c.display.active=new Display.Mode(1440,3168,60);
        c.display.modes=new Display.Mode[]{c.display.active,new Display.Mode(1440,3168,120)};
        check(launchRate(c,cpu)==120,"CPU launch latched an idle LTPO rate");
        c.peak=90; check(launchRate(c,cpu)==60,"CPU launch ignored the system cap");
        c.peak=0; c.mac=true; c.external=true;
        check(launchRate(c,cpu)==60,"CPU launch overstated an external display");
        c.display=null; check(launchRate(c,cpu)==0,"CPU launch invented an unknown display rate");
        c.display=new Display(); c.display.active=new Display.Mode(1440,3168,120);
        c.display.modes=new Display.Mode[]{c.display.active}; c.mac=false; c.external=false;
        List<String> services=Arrays.asList("--gpu","socket","--gpu-only","MercuryPosterExtension");
        check(launchRate(c,services)==120,"services-only rendering missed the selected CPU-display rate");
        check(launchRate(c,Arrays.asList("--gpu","socket","--refresh","60"))==60,
              "CPU fallback overwrote an active GPU's rate");
        check(launchRate(c,Arrays.asList("--gpu","socket","--gpu-not","backboardd","--refresh","60"))==60,
              "CPU refresh changed the apps-only GPU path");
        java.lang.System.out.println("real CPU launch: equal/low hardware rates, limits, legacy, Auto, services-only and GPU controls passed");
    }
    public static void main(String[] args) {
        if (args.length==1 && args[0].equals("cpu")) { cpuChecks(); return; }
        Context c=new Context(); c.display=new Display();
        c.display.active=new Display.Mode(1440,3168,120);
        c.display.modes=new Display.Mode[]{new Display.Mode(1440,3168,60),new Display.Mode(1440,3168,90),
            new Display.Mode(1440,3168,120),new Display.Mode(1440,3168,144),new Display.Mode(1080,2400,240)};
        check(bootRate(c,false)==120,"fresh preference must default to a hardware-bounded 120 Hz");
        c.prefs.saved="AUTO"; check(bootRate(c,false)==144,"explicit Auto was replaced by the new default");
        c.prefs.saved="HZ60"; check(bootRate(c,false)==60,"explicit 60 Hz lost");
        c.prefs.saved="HZ30"; check(bootRate(c,false)==30,"explicit 30 Hz lost");
        c.prefs.saved=null; c.prefs.legacy=true; check(bootRate(c,false)==60,"legacy 60 Hz choice lost");
        c.prefs.legacy=false; check(bootRate(c,false)==144,"explicit legacy uncapped choice lost");
        c.prefs.legacy=null;
        for (int hz : new int[]{30,60,90,120,144}) {
            c.display.modes=new Display.Mode[]{new Display.Mode(1440,3168,hz)};
            c.display.active=c.display.modes[0];
            check(bootRate(c,false)==Math.min(120,hz),"default overstated low-refresh hardware");
            check(bootRate(c,true)==Math.min(60,hz),"small GPU floor lost");
        }
        c.display.active=new Display.Mode(1440,3168,60);
        c.display.modes=new Display.Mode[]{c.display.active,new Display.Mode(1440,3168,120)};
        check(bootRate(c,false)==120,"idle active 60 Hz latched the session below panel capability");
        c.peak=90; check(bootRate(c,false)==60,"system peak cap ignored available modes");
        c.peak=0; c.mac=true; c.external=true;
        check(bootRate(c,false)==60,"external active 60 Hz overstated");
        c.display=null; c.external=false; check(bootRate(c,false)==0,"missing display invented a rate");
        java.lang.System.out.println("real boot options: default120, explicit Auto/60/30, legacy, small, low rate, cap and external passed");
    }
}
'''


def main():
    parser = argparse.ArgumentParser()
    revisions = parser.add_mutually_exclusive_group()
    revisions.add_argument("--baseline")
    revisions.add_argument("--cpu-baseline")
    args = parser.parse_args()
    revision = args.baseline or args.cpu_baseline

    def read(path):
        if revision:
            return subprocess.check_output(["git", "show", f"{revision}:{path}"], cwd=ROOT, text=True)
        return (ROOT / path).read_text()

    source = read("kernel/iokit.cpp")
    values = "struct DictEntry;\n" + source[source.index("struct Value {"):source.index("bool equal(const Value&")]
    functions = "\n".join(block(source, s) for s in ("Value make_num(", "void set_prop(", "void sync_display_timing("))
    native = NATIVE.replace("__VALUES__", values).replace("__FUNCTIONS__", functions)
    gpu = read("app/src/dev/idroid/panel/Gpu.java")
    kernel = read("app/src/dev/idroid/panel/Kernel.java")
    cpu_display = next(line.strip() for line in kernel.splitlines() if "boolean cpuDisplay =" in line)
    java = (JAVA.replace("__ENUM__", block(gpu, "enum RefreshMode {"))
            .replace("__ALLOWED__", block(gpu, "static float allowedRate("))
            .replace("__OPTIONS__", block(gpu, "private static List<String> options("))
            .replace("__LIMITED__", block(gpu, "static int limitedRate("))
            .replace("__CPU_DISPLAY__", cpu_display)
            .replace("__CPU_OPTIONS__", block(kernel, "if (cpuDisplay) {")))
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        cpp = tmp / "refresh.cpp"
        cpp.write_text(native)
        binary = tmp / "refresh"
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-I", str(ROOT), str(cpp), "-o", str(binary)], check=True)
        (tmp / "GuestRefresh.java").write_text(java)
        subprocess.run(["javac", "--release", "8", "-d", str(tmp), str(tmp / "GuestRefresh.java")], check=True)
        cases = (
            ("registry", [str(binary)], "refresh dictionary missing"),
            ("boot", ["java", "-cp", str(tmp), "GuestRefresh"], "fresh preference must default"),
        )
        cpu_case = ("cpu", ["java", "-cp", str(tmp), "GuestRefresh", "cpu"], "CPU launch omitted selected 120 Hz")
        if args.cpu_baseline:
            cases = (cpu_case,)
        elif not args.baseline:
            cases += (cpu_case,)
        for name, command, reason in cases:
            result = subprocess.run(command, text=True, capture_output=True, timeout=30)
            if revision:
                assert result.returncode and reason in result.stderr, (name, result.stdout, result.stderr)
                print(f"baseline {revision} {name}: reproduced {reason}")
            else:
                assert result.returncode == 0, (name, result.stdout, result.stderr)
                print(result.stdout.strip())


if __name__ == "__main__":
    main()
