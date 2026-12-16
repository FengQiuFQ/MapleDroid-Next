# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the speaker thread and activity/service handoff with a synthetic PCM source."""
from pathlib import Path
import subprocess
import tempfile

PANEL = Path(__file__).resolve().parents[2] / "app/src/dev/idroid/panel"

HARNESS = r"""
import java.io.*;
import java.net.SocketTimeoutException;
import java.nio.*;
import java.util.concurrent.*;

class Context {
    static final int RECEIVER_NOT_EXPORTED = 4;
    final AudioManager audio = new AudioManager();
    final PowerManager power = new PowerManager();
    <T> T getSystemService(Class<T> cls) { return cls.cast(cls == PowerManager.class ? power : audio); }
}
class Service extends Context {
    int type;
    boolean deny;
    BroadcastReceiver receiver;
    void registerReceiver(BroadcastReceiver r, IntentFilter f, int... flags) { receiver = r; }
    void unregisterReceiver(BroadcastReceiver r) { if (r != receiver) throw new AssertionError(); receiver = null; }
    void startForeground(int id, Notification n, int... types) {
        if (deny && types.length > 0 && types[0] == 3) throw new SecurityException();
        type = types.length > 0 ? types[0] : 0;
    }
    void onDestroy() {}
    void onTaskRemoved(Intent i) {}
    void stopSelf() { onDestroy(); }
}
class ServiceInfo { static final int FOREGROUND_SERVICE_TYPE_SPECIAL_USE=1, FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK=2; }
class Notification {}
class ComponentName {
    Class<?> cls;
    ComponentName(Context c, Class<?> cls) { this.cls=cls; }
    public boolean equals(Object o) { return o instanceof ComponentName && cls == ((ComponentName)o).cls; }
}
class Intent {
    static final String ACTION_USER_PRESENT="unlock";
    String action; ComponentName task;
    Intent(String a) { action=a; }
    Intent(Class<?> cls) { task=new ComponentName(null,cls); }
    String getAction() { return action; }
    ComponentName getComponent() { return task; }
}
class IntentFilter { IntentFilter(String a) {} void addAction(String a) {} }
abstract class BroadcastReceiver { public abstract void onReceive(Context c, Intent i); }
class Looper { static Looper getMainLooper() { return null; } }
class Handler {
    Handler(Looper l) {}
    static BlockingQueue<Runnable> queue = new LinkedBlockingQueue<>();
    void post(Runnable r) { queue.add(r); }
}
class Log { static void d(String t,String m,Throwable e) {} static void w(String t,String m,Throwable e) {} }
class Build { static class VERSION { static int SDK_INT=37; } }
class PowerManager {
    static final String ACTION_POWER_SAVE_MODE_CHANGED="save", ACTION_DEVICE_IDLE_MODE_CHANGED="idle";
    boolean interactive, saver, idle;
    boolean isInteractive() { return interactive; }
    boolean isPowerSaveMode() { return saver; }
    boolean isDeviceIdleMode() { return idle; }
}
class AudioFocusRequest {
    java.util.function.IntConsumer listener;
    static class Builder {
        AudioFocusRequest request=new AudioFocusRequest();
        Builder(int gain) {}
        Builder setAudioAttributes(AudioAttributes a) { return this; }
        Builder setWillPauseWhenDucked(boolean pause) { return this; }
        Builder setOnAudioFocusChangeListener(java.util.function.IntConsumer l,Handler h) {
            request.listener=l; return this;
        }
        AudioFocusRequest build() { return request; }
    }
}
class AudioManager {
    static final int AUDIOFOCUS_GAIN=1, AUDIOFOCUS_REQUEST_GRANTED=1;
    static final String ACTION_AUDIO_BECOMING_NOISY="noisy";
    AudioFocusRequest held; boolean deny;
    int requestAudioFocus(AudioFocusRequest r) { if (deny) return 0; held=r; return 1; }
    void abandonAudioFocusRequest(AudioFocusRequest r) { if (held != r) throw new AssertionError(); held=null; }
}
class AudioAttributes {
    static final int USAGE_MEDIA=1, CONTENT_TYPE_MUSIC=2;
    static class Builder {
        Builder setUsage(int i) {return this;} Builder setContentType(int i) {return this;}
        AudioAttributes build() {return new AudioAttributes();}
    }
}
class AudioFormat {
    static final int CHANNEL_OUT_MONO=1, CHANNEL_OUT_STEREO=2, ENCODING_PCM_16BIT=2;
    static class Builder {
        Builder setSampleRate(int i){return this;} Builder setChannelMask(int i){return this;}
        Builder setEncoding(int i){return this;} AudioFormat build(){return null;}
    }
}
class AudioTimestamp { long framePosition,nanoTime; }
class AudioTrack {
    static final int MODE_STREAM=1, PERFORMANCE_MODE_LOW_LATENCY=1, SUCCESS=0;
    int frames;
    static int getMinBufferSize(int r,int m,int e) {return 4096;}
    int getBufferSizeInFrames(){return 2880;} void setStartThresholdInFrames(int t){}
    int getPlaybackHeadPosition(){return frames;} int setPlaybackRate(int r){return SUCCESS;}
    boolean getTimestamp(AudioTimestamp t){return false;}
    int write(byte[] b,int o,int n){frames+=n/4; return n;}
    void play(){} void stop(){} void release(){}
    static class Builder {
        Builder setAudioAttributes(AudioAttributes a){return this;} Builder setAudioFormat(AudioFormat f){return this;}
        Builder setBufferSizeInBytes(int n){return this;} Builder setTransferMode(int m){return this;}
        Builder setPerformanceMode(int m){return this;} AudioTrack build(){return new AudioTrack();}
    }
}
class Kernel {
    static int boot;
    static int generation(){return boot;}
    static File home(Context c){return new File("guest");}
}
class SystemClock {
    static long now=10000;
    static long elapsedRealtime(){return now;} static long uptimeMillis(){return now;}
}
class HostSocket extends InputStream {
    static int connections;
    static HostSocket current;
    final BlockingQueue<Integer> chunks = new LinkedBlockingQueue<>();
    final Semaphore reads = new Semaphore(0);
    volatile boolean closed;
    boolean header=true;
    static HostSocket connect(File path){connections++;return current;}
    void setSoTimeout(int ms){}
    InputStream getInputStream(){return this;}
    public int read(){throw new AssertionError();}
    public int read(byte[] data,int off,int len) throws IOException {
        if(header){
            header=false;
            ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).putInt(0x55414449).putInt(48000).putInt(2).putInt(16);
            return 16;
        }
        reads.release();
        int value;
        try { value=chunks.take(); } catch(InterruptedException e){throw new IOException(e);}
        if(value==-1)return -1;
        if(value==-2)throw new SocketTimeoutException();
        java.util.Arrays.fill(data,off,off+len,(byte)value);
        SystemClock.now+=10;
        return len;
    }
    void waitForRead()throws Exception{if(!reads.tryAcquire(3,TimeUnit.SECONDS)) throw new AssertionError("read stalled");}
    void write(int value,int count)throws Exception{
        for(int i=0;i<count;i++){chunks.add(value);waitForRead();}
    }
    public void close()throws IOException{closed=true;chunks.offer(-1);}
}
class MainActivity extends Context {
    boolean mac,watch,finish,changing;
    boolean isFinishing(){return finish;} boolean isChangingConfigurations(){return changing;}
    AudioLink sound;
    void enter(){ START_SOUND }
    void hide(){ STOP_SOUND }
}
class Test {
    static final MainActivity a=new MainActivity();
    static final BackgroundService s=new BackgroundService();
    static void check(boolean ok){if(!ok)throw new AssertionError();}
    static HostSocket music(int count)throws Exception{
        HostSocket socket=HostSocket.current=new HostSocket();
        a.enter();a.sound.start(AudioLink.socketPath(a));socket.waitForRead();
        socket.write(1,count);
        return socket;
    }
    static void stopped(HostSocket socket) {
        check(socket.closed && s.audio.held==null && s.receiver==null);
    }
    static void tests()throws Exception{
        HostSocket off=music(120); a.hide();stopped(off); // no running service
        s.startTest();
        for(int i=0;i<9;i++){
            s.power.interactive=i==0; s.power.saver=i==1; s.power.idle=i==2;
            a.finish=i==3; a.changing=i==4; a.mac=i==5; a.watch=i==6;
            s.audio.deny=i==7; s.deny=i==8;
            HostSocket f=music(120); a.hide();stopped(f);
        }
        s.deny=false;
        HostSocket shortSound=music(40); a.hide();stopped(shortSound);
        HostSocket zeros=music(0);zeros.write(0,140);a.hide();stopped(zeros);
        HostSocket paused=music(120);paused.write(-2,1);a.hide();stopped(paused);
        for(int i=0;i<13;i++){
            HostSocket socket=music(120);
            AudioLink original=a.sound;
            int connections=HostSocket.connections;
            a.hide();
            check(!socket.closed && s.type==3 && s.audio.held!=null);
            socket.write(2,130);
            AudioFocusRequest old=s.audio.held;
            a.enter();check(a.sound==original && s.audio.held==null && s.type==1);
            a.sound.start(AudioLink.socketPath(a));
            socket.write(2,2);check(HostSocket.connections==connections);
            a.hide();old.listener.accept(-1);check(!socket.closed); // stale loss after second handoff
            s.onTaskRemoved(new Intent(Context.class));check(!socket.closed);
            switch(i){
            case 0:case 1:case 2:s.audio.held.listener.accept(-1-i);break;
            case 3:s.receiver.onReceive(s,new Intent("noisy"));break;
            case 4:s.power.saver=true;s.receiver.onReceive(s,new Intent("save"));s.power.saver=false;break;
            case 5:s.onTaskRemoved(new Intent(MainActivity.class));break;
            case 6:Kernel.boot++;a.enter();check(a.sound!=original);a.hide();break;
            case 7:case 8:case 9:
                if(i==9) socket.write(0,99);
                socket.chunks.add(i==7?-2:i==8?-1:0);
                Runnable end=Handler.queue.poll(3,TimeUnit.SECONDS);check(end!=null);end.run();
                break;
            case 10:s.power.idle=true;s.receiver.onReceive(s,new Intent("idle"));s.power.idle=false;break;
            case 11:s.receiver.onReceive(s,new Intent("unlock"));break;
            case 12:BackgroundService.stop();break;
            }
            stopped(socket);check(HostSocket.connections==connections);
        }
        System.out.println("ScreenOffAudio passed: one socket, handoff, silence, focus, power, exit, stale callbacks");
    }
    public static void main(String[] args)throws Exception{
        Thread t=new Thread(() -> {
            try{tests();}catch(Throwable e){e.printStackTrace();System.exit(1);}
        });
        t.setDaemon(true);t.start();t.join(20000);check(!t.isAlive());
    }
}
"""


def main():
    activity = (PANEL / "MainActivity.java").read_text(encoding="utf-8")
    begin = activity.index("final AudioLink startSound")
    start = activity[begin:activity.index("syncMacDisplay();", begin)]
    end = activity.index("if (sound != null)")
    stop = activity[end:activity.index("link.stop();", end)]
    audio = (PANEL / "AudioLink.java").read_text(encoding="utf-8")
    audio = audio[audio.index("final class AudioLink"):].replace("android.os.", "").replace("android.content.", "")
    service = (PANEL / "BackgroundService.java").read_text(encoding="utf-8")
    # Omit only Android's notification and service startup plumbing.
    service = (service[service.index("final class BackgroundService"):service.index("    static void start(Context")]
               + service[service.index("    static void stop()"):service.index("    @Override\n    public int onStartCommand")]
               + "    void startTest(){running=this;foreground(false);}\n"
               + service[service.index("    @Override\n    public void onTaskRemoved"):service.index("    @Override\n    public IBinder")]
               + "}")
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "Test.java"
        src.write_text(HARNESS.replace("START_SOUND", start).replace("STOP_SOUND", stop)
                       + audio + service, encoding="utf-8")
        subprocess.run(["javac", "--release", "8", "-Xlint:-options", str(src)], check=True)
        subprocess.run(["java", "-cp", tmp, "Test"], check=True, timeout=30)


if __name__ == "__main__":
    main()
