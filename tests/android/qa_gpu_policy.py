# SPDX-License-Identifier: GPL-3.0-or-later
"""QA-only replay of the actual GPU startup policy consumers; no device needed."""
from pathlib import Path
import os
import re
import subprocess

panel = "app/src/dev/idroid/panel/Gpu.java"
candidate = Path(panel).read_text()
parent = subprocess.check_output([
    "git", "show", "5705586a6c97e344aaf8437ced60b6cb70005eaf:" + panel
], text=True)


def method(src, prefix):
    i = src.index("    " + prefix)
    return src[i:src.index("\n    }", i) + 6]


prefixes = [
    "enum Driver {", "enum DriverMode {", "enum TurnipMode {", "enum Probe {",
    "static final class Attempt {", "static Host start(", "static Probe probe(",
    "private static List<Attempt> attempts(", "static List<Attempt> attempts(",
    "static void promoteRemembered(", "static List<Attempt> attempts(Device device, List<Driver> drivers, boolean shim, boolean appsOnly) {",
    "private static boolean hasDriver(", "private static List<Driver> drivers(",
    "static boolean preferTurnip(File home, String stamp, Device device) {",
    "static boolean preferTurnip(File home, String stamp, Device device, boolean preferSoc) {",
    "private static String driverIdentity(", "private static List<String> driver(",
    "static String formatRecord(", "private static void remember(", "static void forgetFailed(",
    "private static String stamp(", "static String attemptStamp(", "static boolean capabilityRefused("
]

fixture = r'''
import java.io.*;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
class PolicyReplay {
    static File home;
    static Context context;
    static boolean unknown, transientFailure, switched, customArgs;
    static int switchAt, launched, completed;
    static TurnipMode expectedMode;
    static boolean camera;
    static class Context {
        Info info=new Info(); Prefs prefs=new Prefs(); Manager pm=new Manager();
        Info getApplicationInfo(){return info;}
        Prefs getSharedPreferences(String n,int m){return prefs;}
        Manager getPackageManager(){return pm;}
        String getPackageName(){return "fixture";}
        static final int MODE_PRIVATE=0;
    }
    static class Prefs {
        Map<String,String> values=new HashMap<>();
        String getString(String k,String d){return values.getOrDefault(k,d);}
        Prefs edit(){return this;}
        Prefs putString(String k,String v){values.put(k,v);return this;}
        void apply(){}
    }
    static class Info {String nativeLibraryDir, sourceDir="apk";}
    static class PackageInfo {long lastUpdateTime=1;}
    static class NameNotFoundException extends Exception {}
    static class Manager {PackageInfo getPackageInfo(String n,int f)throws NameNotFoundException{return new PackageInfo();}}
    static class Build {
        static final String FINGERPRINT="system", HARDWARE="hw", DEVICE="board", SOC_MODEL="soc", UNKNOWN="unknown";
        static class VERSION {static final int SDK_INT=37;}
    }
    enum Device {PHONE,PAD,WATCH,MAC;
        static Device selected=WATCH;
        static Device current(Context c){return selected;}
        static int[] macPanelGeometry(Context c){return new int[]{1,1};}
    }
    static class GuestFiles {static String apkId(File f){return unknown?null:"apk";}}
    static class PhoneDisplay {String mode(){return "1x1";}}
    static class Host {Host(Process p,List<String> options){}}
    static class Log {
        static void i(String...s){}
        static void w(String...s){}
        static void w(String a,String b,Exception e){}
    }
    static class Kernel {
        static File home(Context c){return home;}
        static List<String> lines(File f){
            List<String> lines;
            try{lines=Files.readAllLines(f.toPath());}catch(IOException e){lines=Collections.emptyList();}
            if (f.getName().equals(DRIVER) && switchAt==1 && !switched) change();
            return lines;
        }
    }
    static class PosterCache {
        static void refresh(File f)throws IOException{}
        static void refreshEmpty(File f)throws IOException{}
    }
    static boolean supportsHost(){return true;}
    static boolean prefersTurnipSoc(){return false;}
    static boolean cpuAllowed(Context c,File h){return true;}
    static boolean installBundle(Context c,String asset,File dst){return true;}
    static void invalidateStaleCache(Context c,File dir,File host,File bundle){}
    static int[] panel(File h){return null;}
    static List<String> options(Context c,File h,boolean small,boolean enabled){camera=enabled;return new ArrayList<>();}
    static List<String> serviceOptions(File h,boolean restricted,boolean enabled){camera=enabled;return new ArrayList<>();}
    static boolean says(File f,long from,String s){return false;}
    static class Child extends Process {
        final boolean up;
        Child(boolean up){this.up=up;}
        public InputStream getInputStream(){return null;}
        public InputStream getErrorStream(){return null;}
        public OutputStream getOutputStream(){return null;}
        public int waitFor(){return exitValue();}
        public int exitValue(){if(up)throw new IllegalThreadStateException();return 1;}
        public boolean isAlive(){return up;}
        public void destroy(){throw new AssertionError("classifier killed a child");}
    }
    static final String[][] ENVS={
        {"TU_DEBUG=noubwc"}, {"TU_DEBUG=","FD_DEV_FEATURES=enable_tp_ubwc_flag_hint=1"},
        {"TU_DEBUG="}, {"TU_DEBUG=sysmem,noubwc"}};
    static Process launch(List<String> cmd,File dir,File log,boolean small)throws IOException {
        launched++;
        if (cmd.contains("IDROID_VULKAN_DRIVER_NAME="+TURNIP)) {
            List<String> actual=new ArrayList<>();
            for(String arg:cmd)if(arg.startsWith("TU_DEBUG=")||arg.startsWith("FD_DEV_FEATURES="))actual.add(arg);
            if(!actual.equals(Arrays.asList(ENVS[expectedMode.ordinal()])))
                throw new AssertionError("Turnip command no longer matches boot policy: "+actual+" / "+expectedMode);
        }
        boolean up=small && cmd.contains("IDROID_VULKAN_DRIVER_NAME="+TURNIP);
        String reason=transientFailure && launched==1?"allocation failed\n":
            "reims-vgpu: fixture: the device is below the runtime's floor: it lacks feature\n";
        Files.write(log.toPath(),(reason+"gpu-host: no graphics device (status 1)\n").getBytes(),
            StandardOpenOption.CREATE,StandardOpenOption.APPEND);
        if(switchAt==2 && !switched)change();
        return new Child(up);
    }
    static boolean listens(Process p,File f,long from,String socket)throws InterruptedException{return ((Child)p).up;}
    static boolean end(Process p)throws InterruptedException{completed++;return true;}
    static void change(){
        switched=true;
        TurnipMode.values()[(expectedMode.ordinal()+1)%ENVS.length].save(context);
        DriverMode.SYSTEM.save(context);
        Device.selected=Device.PHONE;
        try{new File(home,"gpu-apps-only").createNewFile();}catch(IOException e){throw new AssertionError(e);}
    }
    METHODS
    static void reset(Path root,TurnipMode mode,boolean missing,boolean transientReason,int stage)throws Exception {
        home=Files.createTempDirectory(root,"case").toFile();
        new File(home,"libs").mkdirs();
        context=new Context();context.info.nativeLibraryDir=new File(home,"libs").getPath();
        for(String file:Arrays.asList(HOST,SHIM,TURNIP,PANVK))new File(context.info.nativeLibraryDir,file).createNewFile();
        new File(home,"gpu/tmp").mkdirs();
        Files.write(new File(home,DRIVER).toPath(),Arrays.asList("system","old"));
        expectedMode=mode;mode.save(context);DriverMode.AUTO.save(context);Device.selected=Device.WATCH;
        unknown=missing;transientFailure=transientReason;switchAt=stage;switched=false;launched=completed=0;
        camera=false;customArgs=false;
    }
    static void run(boolean probe,Device expectedDevice,DriverMode expectedDriver,boolean apps)throws Exception {
        launched=completed=0;
        if(probe){if(probe(context)!=(expectedDevice==Device.PHONE?Probe.SERVICES:Probe.APPS))
            throw new AssertionError("probe changed its existing fallback outcome");}
        else if(start(context,home,null,true)==null)throw new AssertionError("boot lost app-capable fallback");
        if(launched<2 || completed!=launched-(probe?0:1))throw new AssertionError("fallback cleanup changed");
        String stamp=attemptStamp(unknown?null:"apk:1:"+context.info.nativeLibraryDir,Build.FINGERPRINT,
            Build.HARDWARE+"|"+Build.DEVICE+"|"+Build.SOC_MODEL,expectedDevice,expectedDriver,expectedMode,apps);
        List<String> expected=new ArrayList<>(Arrays.asList("turnip"));
        if(!stamp.isEmpty()){
            expected.add(stamp);
            if(!transientFailure && !customArgs && expectedDevice!=Device.PHONE)expected.add("small");
        }
        List<String> actual=Files.readAllLines(new File(home,DRIVER).toPath());
        if(!actual.equals(expected))
            throw new AssertionError("record attributed to another policy or qualification: "+actual+" != "+expected
                +" probe="+probe+" mode="+expectedMode+" transient="+transientFailure+" stage="+switchAt);
        if(HAS_CAMERA && !probe && customArgs && camera)throw new AssertionError("camera ignores actual --adapt");
    }
    public static void main(String[] args)throws Exception {
        Path root=Paths.get(args[0]);
        int count=0;
        for(TurnipMode mode:TurnipMode.values())for(boolean probe:new boolean[]{false,true})
            for(boolean missing:new boolean[]{false,true})for(boolean transientReason:new boolean[]{false,true})
                for(int stage:new int[]{1,2}){
                    reset(root,mode,missing,transientReason,stage);
                    run(probe,Device.WATCH,DriverMode.AUTO,false);
                    assert switched:"switch hook not exercised";
                    // A new invocation adopts the changed policy, with no prior small-mode reuse.
                    expectedMode=TurnipMode.values()[(mode.ordinal()+1)%ENVS.length];
                    switchAt=0;
                    run(probe,Device.PHONE,DriverMode.SYSTEM,true);
                    count+=2;
                }
        if(HAS_CAMERA)for(List<String> hostArgs:Arrays.asList(
                Arrays.asList("--adapt"),Arrays.asList("--env","IDROID_VULKAN_ADAPT=1"),
                Arrays.asList("--env","IDROID_VULKAN_ADAPT="),Arrays.asList("--env","IDROID_VULKAN_ADAPT=0"))){
            reset(root,TurnipMode.SAFE,false,false,0);
            Files.write(new File(home,"gpu-host.args").toPath(),hostArgs);
            customArgs=true;
            run(false,Device.WATCH,DriverMode.AUTO,false);
            count++;
        }
        System.out.println("PASS actual stamp/order/command and start/probe "+count+" replay invocations");
    }
}
'''

work = Path(os.environ["RUNNER_TEMP"]) / "policy-replay"
work.mkdir(exist_ok=True)
for name, src in [("parent", parent), ("candidate", candidate)]:
    selected = list(prefixes)
    if "static final class DriverPolicy" in src:
        selected.append("static final class DriverPolicy")
    has_camera = "static boolean cameraEnabled(" in src
    if has_camera:
        selected.append("static boolean cameraEnabled(")
    constants = re.findall(r'^    (?:private )?static final String \w+ = ".*?";', src, re.M)
    methods = "\n".join(constants + [method(src, p) for p in selected])
    methods = re.sub(r"R\.string\.\w+", "0", methods)
    methods = methods.replace("android.content.pm.PackageManager.NameNotFoundException", "NameNotFoundException")
    code = fixture.replace("METHODS", methods).replace("HAS_CAMERA", str(has_camera).lower())
    folder = work / name
    folder.mkdir(exist_ok=True)
    test = folder / "PolicyReplay.java"
    test.write_text(code)
    got = subprocess.run(["java", "-ea", str(test), str(folder)], capture_output=True, text=True)
    if name == "parent":
        assert got.returncode and "AssertionError: Turnip command no longer matches boot policy" in got.stderr, got.stderr
        print("PASS negative control: Next 5705586a launches changed policy under the previous stamp")
    else:
        assert got.returncode == 0, got.stdout + got.stderr
        print(got.stdout, end="")
