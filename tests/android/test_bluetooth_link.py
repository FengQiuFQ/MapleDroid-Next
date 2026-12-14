# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real permission UI and listener on the JVM. No radio, sockets or device."""
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET

APP = Path(__file__).resolve().parents[2] / 'app'
PANEL = APP / 'src/dev/idroid/panel'
STUBS = {
    'android.R': 'public class R { public static class string { public static int cancel; } }',
    'android.os.Build': 'public class Build { public static class VERSION { public static int SDK_INT=33; } }',
    'android.os.Process': 'public class Process { public static int myUid(){return 1;} }',
    'android.util.Log': 'public class Log { public static int w(String tag,String text){return 0;} }',
    'android.system.ErrnoException': 'public class ErrnoException extends Exception {}',
    'android.system.OsConstants': 'public class OsConstants { public static final int SHUT_RDWR=2; }',
    'android.system.Os': '''public class Os {
        public static final Map<FileDescriptor,Runnable> wake=new ConcurrentHashMap<>();
        public static void shutdown(FileDescriptor fd,int how) throws ErrnoException {wake.get(fd).run();}
    }''',
    'android.content.pm.PackageManager': '''public class PackageManager {
        public static final String FEATURE_BLUETOOTH_LE="le";
        public static final int PERMISSION_GRANTED=0;
        public boolean le=true;
        public boolean hasSystemFeature(String feature){return le;}
    }''',
    'android.content.Context': '''public class Context {
        public boolean scan,connect,enabled,denyReceiver;
        public String getPackageName(){return "dev.idroid.panel";}
        public BroadcastReceiver receiver;
        public android.content.pm.PackageManager pm=new android.content.pm.PackageManager();
        public BluetoothManager manager=new BluetoothManager();
        public Context getApplicationContext(){return this;}
        public Context getSharedPreferences(String name,int mode){return this;}
        public boolean getBoolean(String key,boolean value){if(value)throw new AssertionError();return enabled;}
        public Context edit(){return this;}
        public Context putBoolean(String key,boolean value){enabled=value;return this;}
        public void apply(){}
        public static final int RECEIVER_EXPORTED=2;
        public void registerReceiver(BroadcastReceiver r,IntentFilter filter,int flags){registerReceiver(r,filter);}
        public void registerReceiver(BroadcastReceiver r,IntentFilter filter){
            if(denyReceiver)throw new SecurityException();
            if(receiver!=null)throw new AssertionError();receiver=r;
        }
        public void unregisterReceiver(BroadcastReceiver r){
            if(r!=receiver)throw new IllegalArgumentException();receiver=null;
        }
        public <T> T getSystemService(Class<T> c){return c.cast(manager);}
        public android.content.pm.PackageManager getPackageManager(){return pm;}
        public int checkSelfPermission(String p){return (p.endsWith("SCAN")?scan:connect)?0:-1;}
    }''',
    'android.content.BroadcastReceiver': '''public abstract class BroadcastReceiver {
        public abstract void onReceive(Context c,Intent i);
    }''',
    'android.content.IntentFilter': 'public class IntentFilter {public IntentFilter(String s){}}',
    'android.content.Intent': 'public class Intent {public Intent(String a,Object... args){}}',
    'android.content.ActivityNotFoundException': 'public class ActivityNotFoundException extends RuntimeException {}',
    'android.provider.Settings': '''public class Settings {
        public static String ACTION_APPLICATION_DETAILS_SETTINGS;
    }''',
    'android.net.Uri': '''public class Uri {
        public static String target;
        public static Uri fromParts(String scheme,String app,String fragment){target=app;return null;}
    }''',
    'android.app.Activity': '''public class Activity extends Context {
        public int requests,launches;
        public void requestPermissions(String[] p,int code){
            if(code!=4531 || !Arrays.equals(p,new String[]{"android.permission.BLUETOOTH_SCAN",
                    "android.permission.BLUETOOTH_CONNECT"}))throw new AssertionError();
            requests++;
        }
        public String getString(int id){return "#"+id;}
        public void startActivity(Intent intent){launches++;throw new ActivityNotFoundException();}
    }''',
    'android.media.MediaRouter2': '''public class MediaRouter2 {
        public static boolean available=true,denied;
        public static int calls;
        public static MediaRouter2 getInstance(Context c){return new MediaRouter2();}
        public boolean showSystemOutputSwitcher(){
            calls++;
            if(denied)throw new SecurityException();
            return available;
        }
    }''',
    'android.app.AlertDialog': '''public class AlertDialog {
        public interface Click {void run(Object d,int which);}
        public static class Builder {
            public static Builder last;
            public Click positive,neutral; public String message;
            public Builder(Activity a){last=this;}
            public Builder setTitle(int s){return this;}
            public Builder setMessage(int s){return this;}
            public Builder setMessage(String s){message=s;return this;}
            public Builder setPositiveButton(int s,Click c){positive=c;return this;}
            public Builder setNeutralButton(int s,Click c){neutral=c;return this;}
            public Builder setNegativeButton(int s,Click c){return this;}
            public void show(){}
        }
    }''',
    'android.widget.Toast': '''public class Toast {
        public static int last,LENGTH_LONG;
        public static Toast makeText(Context c,int id,int t){last=id;return new Toast();}
        public void show(){}
    }''',
    'android.bluetooth.BluetoothManager': '''public class BluetoothManager {
        public BluetoothAdapter adapter=new BluetoothAdapter();
        public BluetoothAdapter getAdapter(){return adapter;}
    }''',
    'android.bluetooth.BluetoothAdapter': '''public class BluetoothAdapter {
        public static final String ACTION_STATE_CHANGED="state";
        public boolean on,fail;
        public boolean isEnabled(){if(fail) throw new SecurityException(); return on;}
    }''',
    'android.net.LocalSocket': '''public class LocalSocket implements Closeable {
        final FileDescriptor fd=new FileDescriptor(); final int uid;
        final CountDownLatch done=new CountDownLatch(1);
        public final CountDownLatch closed=new CountDownLatch(1);
        public LocalSocket(int id){uid=id;android.system.Os.wake.put(fd,done::countDown);}
        public LocalSocket getPeerCredentials(){return this;}
        public int getUid(){return uid;}
        public FileDescriptor getFileDescriptor(){return fd;}
        public InputStream getInputStream(){return new InputStream(){public int read() throws IOException {
            try{done.await();}catch(InterruptedException e){throw new IOException(e);}return -1;
        }};}
        public OutputStream getOutputStream(){return new ByteArrayOutputStream();}
        public void close(){closed.countDown();}
    }''',
    'android.net.LocalServerSocket': '''public class LocalServerSocket {
        public static LocalServerSocket last;
        public final String name;
        public static boolean busy;
        public boolean closed;
        final FileDescriptor fd=new FileDescriptor();
        public final BlockingQueue<LocalSocket> queue=new LinkedBlockingQueue<>();
        public LocalServerSocket(String name) throws IOException {
            if(busy)throw new IOException();this.name=name;last=this;
            android.system.Os.wake.put(fd,()->queue.add(new LocalSocket(-1)));
        }
        public FileDescriptor getFileDescriptor(){return fd;}
        public LocalSocket accept() throws IOException {
            try{LocalSocket s=queue.take();if(s.uid<0)throw new IOException();return s;}
            catch(InterruptedException e){throw new IOException(e);}
        }
        public void close() throws IOException {closed=true;}
    }''',
}

TEST = '''
import android.app.Activity;
import android.app.AlertDialog.Builder;
import android.media.MediaRouter2;
import android.net.*;
import android.os.Build;
class Radio {
    static final CountDownLatch active=new CountDownLatch(1);
    static volatile boolean canceled;
    Radio(Context c){}
    void run(InputStream in,OutputStream out) throws IOException,InterruptedException {active.countDown();in.read();}
    boolean connected(){return true;}
    void cancel(){canceled=true;}
}
public class LinkTest {
    static Activity a=new Activity();
    static void check(boolean b){if(!b) throw new AssertionError();}
    static void idle(){check(!BluetoothLink.running()&&!BluetoothLink.connected()&&a.receiver==null);}
    static Builder show(){BluetoothSettings.show(a); return Builder.last;}
    static String boot(){
        ProcessBuilder kernel=new ProcessBuilder("ikernel");
        kernel.environment().clear();
        BluetoothLink.start(a,kernel);
        String name=kernel.environment().get("IDROID_BT_SOCKET");
        if(name!=null)check(name.startsWith("idroid.bt.1.") && name.equals(LocalServerSocket.last.name));
        return name;
    }
    static void start(){check(boot()!=null);}
    public static void main(String[] args) throws Exception {
        BluetoothAdapter adapter=a.manager.adapter;
        a.scan=a.connect=adapter.on=true;
        check(boot()==null && LocalServerSocket.last==null); // OS grants alone
        Build.VERSION.SDK_INT=30;check(show().positive==null);
        Build.VERSION.SDK_INT=31;a.pm.le=false;check(show().positive==null);a.pm.le=true;
        a.scan=a.connect=false;Builder disabled=show();check(a.requests==0);
        check(disabled.neutral==null);
        Build.VERSION.SDK_INT=34;
        show().neutral.run(null,0);
        check(MediaRouter2.calls==1 && a.requests==0 && !a.enabled && a.launches==0);
        MediaRouter2.available=false;
        show().neutral.run(null,0);
        check(android.widget.Toast.last==R.string.bt_output_unavailable);
        android.widget.Toast.last=-1;
        MediaRouter2.denied=true;
        show().neutral.run(null,0);
        check(android.widget.Toast.last==R.string.bt_output_unavailable && MediaRouter2.calls==3);
        check(a.requests==0 && !a.enabled && a.launches==0);
        Build.VERSION.SDK_INT=31;
        disabled.positive.run(null,0);check(a.requests==1);
        for(int[] denied:new int[][]{{},{0},{0,-1},{0,0}}){
            a.scan=true;BluetoothSettings.result(a,denied);
            check(!a.enabled && boot()==null);idle();
        }
        a.connect=true;BluetoothSettings.result(a,new int[]{0,-1});check(!a.enabled);
        Builder.last.positive.run(null,0);check(a.getPackageName().equals(android.net.Uri.target));
        BluetoothSettings.result(a,new int[]{0,0});
        check(a.enabled && a.requests==1 && LocalServerSocket.last==null); // next boot
        adapter.on=false;check(boot()==null);
        adapter.on=adapter.fail=true;check(boot()==null);adapter.fail=false;
        a.manager.adapter=null;check(boot()==null);a.manager.adapter=adapter;
        LocalServerSocket.busy=true;check(boot()==null);idle();LocalServerSocket.busy=false;
        a.denyReceiver=true;check(boot()==null && LocalServerSocket.last.closed);idle();
        a.denyReceiver=false;start();check(BluetoothLink.running() && !BluetoothLink.connected());
        check(boot()==null && BluetoothLink.running()); // one listener, no second kernel
        check(show().message.startsWith(a.getString(R.string.bt_listening)+"\\n"));
        LocalServerSocket server=LocalServerSocket.last;
        LocalSocket other=new LocalSocket(2);server.queue.add(other);
        check(other.closed.await(3,TimeUnit.SECONDS) && Radio.active.getCount()==1);
        LocalSocket controller=new LocalSocket(1);server.queue.add(controller);
        check(Radio.active.await(3,TimeUnit.SECONDS) && BluetoothLink.connected());
        check(show().message.startsWith(a.getString(R.string.bt_connected)+"\\n"));
        BroadcastReceiver stale=a.receiver;
        Builder.last.positive.run(null,0);idle();
        check(server.closed && Radio.canceled && !a.enabled && controller.closed.await(3,TimeUnit.SECONDS));
        Build.VERSION.SDK_INT=33;BluetoothLink.enable(a,true);start();
        adapter.on=false;stale.onReceive(a,null);check(BluetoothLink.running());
        a.receiver.onReceive(a,null);idle();adapter.on=true;
        for(int i=0;i<30;i++){start();BluetoothLink.stop();BluetoothLink.stop();idle();}
        start();a.scan=false;BluetoothLink.checkPermission(a);idle();check(!a.enabled);
        a.scan=true;check(boot()==null);idle(); // re-grant alone never re-enables a revoked bridge
        show().positive.run(null,0);start();check(!server.name.equals(LocalServerSocket.last.name));
        a.connect=false;BluetoothLink.checkPermission(a);idle();check(!a.enabled);
        a.connect=true;BluetoothLink.enable(a,true);a.scan=false;check(boot()==null && !a.enabled);
        check(a.requests==1);System.out.println("Bluetooth UI, gate and listener lifecycle passed");
    }
}
'''


def test_bluetooth_link():
    strings = [s.attrib['name'] for s in ET.parse(APP / 'res/values/bluetooth.xml').getroot()]
    fields = ''.join(f'static final int {key}={i};' for i, key in enumerate(strings))
    stubs = {**STUBS, 'dev.idroid.panel.LinkTest': TEST + 'class R {static class string {' + fields + '}}'}
    imports = ('import java.io.*;import java.util.*;import java.util.concurrent.*;'
               'import android.content.*;import android.bluetooth.*;')
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for key, body in stubs.items():
            package, _, name = key.rpartition('.')
            (root / (name + '.java')).write_text(f'package {package};{imports}\n{body}', encoding='utf-8')
        subprocess.run(['javac', '--release', '8', '-Xlint:-options', '-encoding', 'UTF-8', '-d', tmp,
                        *root.glob('*.java'), PANEL / 'BluetoothLink.java', PANEL / 'BluetoothSettings.java'], check=True)
        subprocess.run(['java', '-cp', tmp, 'dev.idroid.panel.LinkTest'], timeout=15, check=True)


if __name__ == '__main__':
    test_bluetooth_link()
