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
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;

class Process {
    static final int THREAD_PRIORITY_URGENT_AUDIO=-19, THREAD_PRIORITY_AUDIO=-16, THREAD_PRIORITY_URGENT_DISPLAY=-8;
    static int reject;
    static final java.util.List<Integer> calls=new java.util.ArrayList<>();
    static void setThreadPriority(int priority){
        calls.add(priority);
        if(reject>0 && calls.size()==1)throw new SecurityException();
        if(reject==2)throw new IllegalArgumentException();
    }
}
class Context {
    static final int RECEIVER_NOT_EXPORTED = 4;
    static final int MODE_PRIVATE = 0;
    Boolean optIn;
    Context getApplicationContext(){return this;}
    Boolean effects;
    SharedPreferences getSharedPreferences(String name,int mode){Test.check("panel".equals(name));return this::getBoolean;}
    boolean getBoolean(String key,boolean fallback){
        if("audio-effects".equals(key)){
            Test.check(!fallback);
            return effects==null?fallback:effects;
        }
        Test.check("stopPhoneOnTaskRemoval".equals(key) && !fallback);
        return optIn == null ? fallback : optIn;
    }
    final ActivityManager tasks=new ActivityManager();
    final AudioManager audio = new AudioManager();
    final PowerManager power = new PowerManager();
    <T> T getSystemService(Class<T> cls) {
        if(cls==ActivityManager.class)return cls.cast(tasks);
        return cls.cast(cls == PowerManager.class ? power : audio);
    }
}
interface SharedPreferences { boolean getBoolean(String key,boolean fallback); }
class ActivityManager {
    static class AppTask {
        Intent baseIntent;
        AppTask(Intent i){baseIntent=i;}
        AppTask getTaskInfo(){return this;}
    }
    final java.util.List<AppTask> list=new java.util.ArrayList<>();
    boolean fail;
    Runnable afterSnapshot;
    java.util.List<AppTask> getAppTasks(){
        if(fail)throw new SecurityException();
        java.util.List<AppTask> snapshot=new java.util.ArrayList<>(list);
        Runnable hook=afterSnapshot;afterSnapshot=null;
        if(hook!=null)hook.run();
        return snapshot;
    }
}
enum Device {
    PHONE, OTHER;
    static Device selected=PHONE;
    static Device current(Context c){return selected;}
    File home(Context c){return new File("guest");}
}
class DownloadService {static boolean active; static boolean running(){return active;}}
class Installer {
    static boolean pending;
    static boolean busy(){return pending;}
    static final BlockingQueue<Runnable> tasks=new LinkedBlockingQueue<>();
    static final Executor worker=tasks::add;
    AFTER_PENDING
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
    static BlockingQueue<Runnable> delayed = new LinkedBlockingQueue<>();
    void post(Runnable r) { queue.add(r); }
    void postDelayed(Runnable r,long ms) { if(ms<=0 || ms>500)throw new AssertionError(); delayed.add(r); }
    void removeCallbacks(Runnable r) { queue.removeIf(x->x==r); delayed.removeIf(x->x==r); }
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
    static final int AUDIOFOCUS_LOSS=-1, AUDIOFOCUS_LOSS_TRANSIENT=-2, AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK=-3;
    static final int MODE_NORMAL=0, MODE_IN_CALL=2, MODE_IN_COMMUNICATION=3;
    interface OnModeChangedListener { void onModeChanged(int mode); }
    OnModeChangedListener modeListener;
    Executor modeExecutor;
    void addOnModeChangedListener(Executor executor,OnModeChangedListener listener){
        Test.check(Build.VERSION.SDK_INT>=31 && modeListener==null);
        modeExecutor=executor;modeListener=listener;
    }
    void removeOnModeChangedListener(OnModeChangedListener listener){
        Test.check(listener==modeListener);modeListener=null;modeExecutor=null;
    }
    void changeMode(int value){
        mode=value;
        OnModeChangedListener listener=modeListener;
        if(listener!=null)modeExecutor.execute(()->listener.onModeChanged(value));
    }
    volatile int mode;
    int requests;
    boolean pauseModeRead;
    Thread modeReader;
    final Semaphore observed = new Semaphore(0), resume = new Semaphore(0);
    int getMode(){
        int result=mode;
        if(pauseModeRead){
            pauseModeRead=false;
            modeReader=Thread.currentThread();
            observed.release();
            resume.acquireUninterruptibly();
        }
        return result;
    }
    static final String ACTION_AUDIO_BECOMING_NOISY="noisy";
    AudioFocusRequest held; boolean deny;
    int requestAudioFocus(AudioFocusRequest r) {
        Test.check(Test.s.type==Test.serviceType(true)); // Promote the media FGS before focus.
        requests++; if (deny) return 0; held=r; return 1;
    }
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
    static final int PLAYSTATE_PLAYING=3;
    static AudioTrack current;
    int frames, state, lastSample, audibleFrames, plays;
    float volume=1;
    boolean stall,failWrite,lowLatency;
    final CountDownLatch released=new CountDownLatch(1);
    volatile boolean inputEnded;
    final CountDownLatch drainObserved=new CountDownLatch(1);
    AudioTrack(){current=this;}
    int getPlayState(){return state;}
    static int getMinBufferSize(int r,int m,int e) {return 4096;}
    int getBufferSizeInFrames(){return 2880;} void setStartThresholdInFrames(int t){Test.check(t==1200);}
    int getPlaybackHeadPosition(){
        if(inputEnded && stall)drainObserved.countDown();
        return stall?0:frames;
    } int setPlaybackRate(int r){return SUCCESS;}
    boolean getTimestamp(AudioTimestamp t){return false;}
    int write(byte[] b,int o,int n){
        if(failWrite)return -1;
        frames+=n/4;lastSample=b[o];
        if(volume>0 && b[o]!=0)audibleFrames+=n/4;
        return n;
    }
    int setVolume(float value){Test.check(released.getCount()!=0);volume=value;return SUCCESS;}
    void play(){plays++;state=PLAYSTATE_PLAYING;} void stop(){state=1;} void release(){released.countDown();}
    void pause(){state=2;} void flush(){if(state!=2)throw new AssertionError();frames=0;}
    static class Builder {
        Builder setAudioAttributes(AudioAttributes a){return this;} Builder setAudioFormat(AudioFormat f){return this;}
        boolean low;
        Builder setBufferSizeInBytes(int n){Test.check(n==11520);return this;} Builder setTransferMode(int m){return this;}
        Builder setPerformanceMode(int m){Test.check(m==PERFORMANCE_MODE_LOW_LATENCY);low=true;return this;}
        AudioTrack build(){AudioTrack track=new AudioTrack();track.lowLatency=low;return track;}
    }
}
class Kernel {
    static int boot;
    static Object stats=new Object();
    static boolean answers;
    static int stops;
    static boolean panelAnswers(Context c){return answers;}
    static Runnable beforeClaim;
    static void restart(Context c,java.util.function.BooleanSupplier claim){
        Test.check(Thread.holdsLock(Kernel.class));
        if(beforeClaim!=null)beforeClaim.run();
        if(claim.getAsBoolean()){stops++;boot++;}
    }
    static int generation(){return boot;}
    static File home(Context c){return new File("guest");}
}
class SystemClock {
    static long now=10000;
    static long elapsedRealtime(){return now;} static long uptimeMillis(){return now;}
}
class HostSocket extends InputStream {
    final ByteArrayOutputStream sent=new ByteArrayOutputStream();
    OutputStream getOutputStream(){return sent;}
    static int connections;
    static HostSocket current;
    final BlockingQueue<Integer> chunks = new LinkedBlockingQueue<>();
    final Semaphore reads = new Semaphore(0);
    final Semaphore idleObserved = new Semaphore(0), publishIdle = new Semaphore(0);
    final CountDownLatch eofRead=new CountDownLatch(1);
    Thread idleReader;
    volatile boolean closed;
    volatile boolean eof;
    boolean header=true;
    int nextLength;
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
        if(eof)return -1;
        int value;
        try { value=chunks.take(); } catch(InterruptedException e){throw new IOException(e);}
        if(value==-1){
            eof=true;
            AudioTrack.current.inputEnded=true;
            eofRead.countDown();
            return -1;
        }
        if(value==-2){AudioTrack.current.inputEnded=true;throw new SocketTimeoutException();}
        if(value==-3){
            idleReader=Thread.currentThread();
            idleObserved.release();
            publishIdle.acquireUninterruptibly();
            throw new SocketTimeoutException();
        }
        if(nextLength>0){
            if(nextLength>len)throw new AssertionError();
            len=nextLength;nextLength=0;
        }
        java.util.Arrays.fill(data,off,off+len,(byte)value);
        SystemClock.now+=10;
        return len;
    }
    void waitForRead()throws Exception{if(!reads.tryAcquire(3,TimeUnit.SECONDS)) throw new AssertionError("read stalled");}
    void write(int value,int count)throws Exception{
        for(int i=0;i<count;i++){chunks.add(value);waitForRead();}
    }
    void fragment(int value,int bytes)throws Exception{nextLength=bytes;write(value,1);}
    public void close()throws IOException{closed=true;chunks.offer(-1);}
}
class Writer {
    final Object queueLock=new Object();
    final PanelOutbox outbox=new PanelOutbox();
    final HostSocket socket=new HostSocket();
    boolean running=false; // drain queued input, then exit
    PANEL_WRITE_LOOP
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
    static int serviceType(boolean media){
        return Build.VERSION.SDK_INT<29?0:(Build.VERSION.SDK_INT>=34?1:0)|(media?2:0);
    }
    static HostSocket music(int count)throws Exception{
        return music(count,false);
    }
    static HostSocket music(int count,boolean newBoot)throws Exception{
        HostSocket socket=HostSocket.current=new HostSocket();
        a.enter();
        if(newBoot)Kernel.boot++; // Kernel.boot runs after onStart takes the speaker
        a.sound.start(a,AudioLink.socketPath(a));socket.waitForRead();
        socket.write(1,count);
        return socket;
    }
    static Runnable event()throws Exception {
        Runnable r=Handler.queue.poll(3,TimeUnit.SECONDS);check(r!=null);return r;
    }
    static void confirm(HostSocket socket)throws Exception {
        check(!socket.closed && s.type==serviceType(false) && s.audio.held==null && s.receiver!=null);
        int before=AudioTrack.current.frames;
        socket.chunks.add(2);
        Runnable request=event();
        check(AudioTrack.current.frames==before);
        request.run();
        if(s.audio.held==null)throw new AssertionError("handoff callback did not acquire focus: closed="
                +socket.closed+", receiver="+(s.receiver!=null)+", type="+s.type+", mode="+s.audio.mode);
        socket.waitForRead();
        check(!socket.closed && s.type==serviceType(true) && s.audio.held!=null && AudioTrack.current.frames>before);
    }
    static void stopped(HostSocket socket) {
        check(socket.closed && s.audio.held==null && s.receiver==null);
    }
    static void swipe()throws Exception{
        Intent main=new Intent(MainActivity.class);
        s.onTaskRemoved(main);
        check(Installer.tasks.isEmpty() && Kernel.stops==0);
        s.optIn=true;
        s.onTaskRemoved(null);s.onTaskRemoved(new Intent(Context.class));
        Device.selected=Device.OTHER;s.onTaskRemoved(main);Device.selected=Device.PHONE;
        Installer.pending=true;s.onTaskRemoved(main);Installer.pending=false;
        DownloadService.active=true;s.onTaskRemoved(main);DownloadService.active=false;
        check(Installer.tasks.isEmpty());
        HostSocket screen=music(10);
        a.hide();confirm(screen);
        check(!screen.closed && Installer.tasks.isEmpty());
        s.onTaskRemoved(main);stopped(screen);check(s.audio.held==null);
        s.optIn=false;Installer.tasks.remove().run();s.optIn=true;
        s.onTaskRemoved(main);Kernel.boot++;Installer.tasks.remove().run();
        s.onTaskRemoved(main);Installer.pending=true;Installer.tasks.remove().run();Installer.pending=false;
        s.onTaskRemoved(main);DownloadService.active=true;Installer.tasks.remove().run();DownloadService.active=false;
        s.tasks.fail=true;s.onTaskRemoved(main);Installer.tasks.remove().run();s.tasks.fail=false;
        s.tasks.list.add(new ActivityManager.AppTask(main));
        s.onTaskRemoved(main);Installer.tasks.remove().run();s.tasks.list.clear();
        // Reopen after the task snapshot, before the new boot can take Kernel.class.
        s.tasks.afterSnapshot=()->{check(Thread.holdsLock(Kernel.class));a.enter();};
        s.onTaskRemoved(main);Installer.tasks.remove().run();s.tasks.afterSnapshot=null;
        check(a.sound!=null && Kernel.stops==0);a.hide();
        // A launcher task exists but has not entered onStart by the time restart gets the boot lock.
        Kernel.beforeClaim=()->s.tasks.list.add(new ActivityManager.AppTask(main));
        s.onTaskRemoved(main);Installer.tasks.remove().run();s.tasks.list.clear();
        check(Kernel.stops==0);
        // A panel already starting while the worker is waiting for that lock cancels the claim.
        Kernel.beforeClaim=a::enter;
        s.onTaskRemoved(main);Installer.tasks.remove().run();Kernel.beforeClaim=null;
        check(a.sound!=null && Kernel.stops==0);a.hide();
        // Disabling and re-enabling in Settings does not reauthorize a pending swipe.
        Kernel.beforeClaim=()->{BackgroundService.cancelRemoval();s.optIn=false;s.optIn=true;};
        s.onTaskRemoved(main);Installer.tasks.remove().run();Kernel.beforeClaim=null;
        check(Kernel.stops==0);
        // A disable during the last task query also vetoes the stop.
        Kernel.beforeClaim=()->s.tasks.afterSnapshot=()->s.optIn=false;
        s.onTaskRemoved(main);Installer.tasks.remove().run();Kernel.beforeClaim=null;
        check(!s.optIn && Kernel.stops==0);s.optIn=true;
        // A new opt-in during the last query cannot revive the withdrawn permission.
        Kernel.beforeClaim=()->s.tasks.afterSnapshot=()->{
            BackgroundService.cancelRemoval();s.optIn=false;s.optIn=true;
        };
        s.onTaskRemoved(main);Installer.tasks.remove().run();Kernel.beforeClaim=null;
        check(s.optIn && Kernel.stops==0);
        File home=Device.PHONE.home(s);
        InstallJobs jobs=new InstallJobs(home);
        File source=new File(jobs.inbox,InstallJobs.newId());
        check(source.mkdirs());
        s.onTaskRemoved(main);Installer.tasks.remove().run();
        File claim=new File(home,"root/private/var/mobile/Library/iDroidInstallTransactions/"+source.getName());
        check(claim.mkdirs() && source.renameTo(new File(claim,"input")));
        s.onTaskRemoved(main);Installer.tasks.remove().run();
        InstallJobs.deletePart(claim);
        Kernel.stats=null;s.onTaskRemoved(main);Installer.tasks.remove().run();
        check(Kernel.stops==0);
        Kernel.answers=true;s.onTaskRemoved(main);Installer.tasks.remove().run();check(Kernel.stops==1);
        Kernel.stats=new Object();s.onTaskRemoved(main);Installer.tasks.remove().run();check(Kernel.stops==2);
        s.optIn=null;
        System.out.println("Swipe passed: opt-in, screen off, release, busy, inbox, transaction, reopen, boot, reattach");
    }
    static void effects()throws Exception{
        for(Device device:new Device[]{Device.PHONE,Device.OTHER}){
            Device.selected=device;
            for(Boolean choice:new Boolean[]{null,true,false}){
                a.effects=choice;
                HostSocket socket=music(10);
                check(AudioTrack.current.lowLatency==(device!=Device.PHONE || !Boolean.TRUE.equals(choice)));
                s.power.interactive=true;a.hide();stopped(socket);s.power.interactive=false;
            }
        }
        Device.selected=Device.PHONE;
        a.effects=true;
        HostSocket socket=music(10);
        AudioTrack track=AudioTrack.current;
        a.hide();confirm(socket);
        a.effects=false;
        a.enter();event().run();
        socket.write(2,1);
        check(AudioTrack.current==track && !track.lowLatency && track.lastSample==2);
        HostSocket next=HostSocket.current=new HostSocket();
        socket.chunks.add(-1);next.waitForRead();next.write(1,1);
        check(AudioTrack.current!=track && AudioTrack.current.lowLatency);
        s.power.interactive=true;a.hide();stopped(next);s.power.interactive=false;
        a.effects=null;
        System.out.println("Audio effects passed: phone opt-in, 60/25 ms, handoff, reconnect, non-phone default");
    }
    static void screenExit()throws Exception{
        // A removed task must not acquire focus or restart its socket even if
        // its first audible screen-off packet has already posted the request.
        for(boolean effects:new boolean[]{false,true}){
            a.effects=effects;
            HostSocket socket=music(10);
            AudioTrack track=AudioTrack.current;
            int frames=track.frames, requests=s.audio.requests, connects=HostSocket.connections;
            int boot=Kernel.boot;
            a.hide();socket.chunks.add(2);
            Runnable focus=event();
            s.onTaskRemoved(new Intent(MainActivity.class));
            focus.run();
            stopped(socket);
            check(track.released.await(2,TimeUnit.SECONDS));
            check(s.audio.requests==requests && track.frames==frames && HostSocket.connections==connects);
            check(Kernel.boot==boot && Installer.tasks.isEmpty());
        }
        a.effects=null;
        System.out.println("Screen exit passed: no late focus, PCM, socket or guest restart in either mixer mode");
    }
    static void notificationModes()throws Exception{
        for(int api:new int[]{37,31,30,26}){
            Build.VERSION.SDK_INT=api;s.startTest();
            for(int loss:new int[]{AudioManager.AUDIOFOCUS_LOSS_TRANSIENT,
                    AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK}){
                if(api<31){
                    HostSocket legacy=music(10);a.hide();confirm(legacy);
                    AudioFocusRequest focus=s.audio.held;
                    focus.listener.accept(loss);stopped(legacy);
                    focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
                    check(s.audio.modeListener==null && Handler.delayed.isEmpty());
                    Kernel.boot++;
                    continue;
                }
                for(int mode:new int[]{AudioManager.MODE_IN_CALL,AudioManager.MODE_IN_COMMUNICATION}){
                    HostSocket socket=music(10);a.hide();confirm(socket);
                    AudioFocusRequest focus=s.audio.held;
                    focus.listener.accept(loss);
                    AudioManager.OnModeChangedListener observer=s.audio.modeListener;
                    s.audio.changeMode(mode); // No repeated focus loss is delivered.
                    if(api>=31){
                        s.audio.mode=AudioManager.MODE_NORMAL; // Queued events retain the call mode.
                        focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN); // GAIN may overtake mode delivery.
                    }
                    Runnable change=Handler.queue.poll(100,TimeUnit.MILLISECONDS);
                    if(change!=null)change.run();
                    if(!socket.closed)throw new AssertionError(
                            "communication during notification did not retire locked output: API "+api+", mode "+mode);
                    stopped(socket);
                    check(s.audio.modeListener==null && Handler.delayed.isEmpty());
                    s.audio.changeMode(AudioManager.MODE_NORMAL);
                    focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
                    check(socket.closed && s.audio.held==null);
                    Kernel.boot++;
                    // A queued observer from the retired handoff cannot stop a replacement.
                    HostSocket next=music(10);a.hide();confirm(next);
                    if(observer!=null)observer.onModeChanged(mode);
                    next.write(4,2);check(!next.closed && AudioTrack.current.volume==1);
                    s.onTaskRemoved(new Intent(MainActivity.class));stopped(next);Kernel.boot++;
                }
                HostSocket normal=music(10);a.hide();confirm(normal);
                AudioFocusRequest focus=s.audio.held;
                focus.listener.accept(loss);
                focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
                normal.write(4,2);check(AudioTrack.current.volume==1 && Handler.delayed.isEmpty());
                s.onTaskRemoved(new Intent(MainActivity.class));stopped(normal);
                check(s.audio.modeListener==null);Kernel.boot++;
            }
            if(api>=31){
                HostSocket returned=music(10);AudioLink original=a.sound;a.hide();confirm(returned);
                AudioFocusRequest focus=s.audio.held;
                focus.listener.accept(AudioManager.AUDIOFOCUS_LOSS_TRANSIENT);
                s.audio.changeMode(AudioManager.MODE_IN_CALL);
                s.audio.mode=AudioManager.MODE_NORMAL;
                focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
                a.enter();check(a.sound==original);
                Runnable callMode=event(), release=event();
                callMode.run();release.run();
                returned.write(3,1);returned.write(-2,1);
                check(AudioTrack.current.frames==0 && AudioTrack.current.state==2);
                returned.write(4,1);
                check(AudioTrack.current.frames>0 && AudioTrack.current.lastSample==4);
                s.power.interactive=true;a.hide();stopped(returned);s.power.interactive=false;
                Kernel.boot++;
            }
            check(Handler.queue.isEmpty() && Handler.delayed.isEmpty());
        }
        System.out.println("Notification mode passed: API 31/37 call events, queued reclaim, normal gain, stale observers and cleanup; API 26/30 retain terminal focus policy");
    }
    static void notification()throws Exception{
        s.startTest();
        s.power.interactive=true;
        HostSocket foreground=music(10);
        check(s.audio.held==null && AudioTrack.current.audibleFrames>0);
        foreground.write(3,4);
        check(AudioTrack.current.lastSample==3 && AudioTrack.current.audibleFrames>0);
        a.hide();stopped(foreground);
        s.power.interactive=false;
        for(boolean effects:new boolean[]{false,true}){
            a.effects=effects;
            for(boolean waking:new boolean[]{false,true}){
                for(int loss:new int[]{AudioManager.AUDIOFOCUS_LOSS_TRANSIENT,
                        AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK}){
                    HostSocket socket=music(10);
                    AudioLink original=a.sound;
                    AudioTrack track=AudioTrack.current;
                    check(s.audio.held==null); // Foreground notification control owns no focus request.
                    socket.write(2,2);check(track.volume==1 && track.lastSample==2);
                    a.hide();confirm(socket);
                    AudioFocusRequest focus=s.audio.held;
                    int connections=HostSocket.connections, requests=s.audio.requests, plays=track.plays;
                    focus.listener.accept(loss);
                    if(socket.closed || s.audio.held!=focus || s.type!=3)
                        throw new AssertionError("notification permanently retired the locked speaker: "+loss);
                    check(track.volume==(loss==AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK
                            ? 0.2f : 0f));
                    int audible=track.audibleFrames;
                    socket.write(3,30);
                    if(loss==AudioManager.AUDIOFOCUS_LOSS_TRANSIENT)
                        check(track.audibleFrames==audible && track.lastSample==3);
                    else
                        check(track.audibleFrames>audible && track.lastSample==3);
                    s.power.interactive=waking; // GAIN must also work on the secure lock screen.
                    focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
                    socket.write(4,2);
                    check(track.volume==1 && track.audibleFrames>audible && track.lastSample==4);
                    check(AudioTrack.current==track && HostSocket.connections==connections
                            && s.audio.requests==requests && track.plays==plays && Kernel.stops==0 && s.type==3);
                    s.onTaskRemoved(new Intent(MainActivity.class));stopped(socket);
                    focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
                    check(socket.closed && HostSocket.connections==connections && s.type==1);
                    s.power.interactive=false;
                    Kernel.boot++;
                }
            }
            for(int end=0;end<10;end++){
                HostSocket socket=music(10);a.hide();confirm(socket);
                AudioTrack track=AudioTrack.current;
                AudioFocusRequest focus=s.audio.held;
                int connects=HostSocket.connections, plays=track.plays;
                focus.listener.accept(AudioManager.AUDIOFOCUS_LOSS_TRANSIENT);
                socket.write(3,2);
                switch(end){
                case 0:case 1:
                    // User pause (aligned idle) or EOF retires the session even
                    // when GAIN beats the posted service cleanup.
                    socket.chunks.add(end==0?-2:-1);
                    Runnable cleanup=event();
                    focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
                    check(track.state==1 && track.plays==plays);
                    cleanup.run();
                    break;
                case 2:focus.listener.accept(AudioManager.AUDIOFOCUS_LOSS);break;
                case 3:s.receiver.onReceive(s,new Intent("noisy"));break;
                case 4:
                    s.audio.mode=AudioManager.MODE_IN_CALL;
                    focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
                    s.audio.mode=AudioManager.MODE_NORMAL;
                    break;
                case 5:Kernel.boot++;focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);break;
                case 6:s.power.saver=true;focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);s.power.saver=false;break;
                case 7:s.onTaskRemoved(new Intent(MainActivity.class));break;
                case 8:case 9:
                    track.stall=true;
                    socket.write(3,2); // Queue frames after freezing the playback head.
                    socket.chunks.add(end==8?-1:-2);
                    if(end==8)check(socket.eofRead.await(2,TimeUnit.SECONDS));
                    check(track.drainObserved.await(2,TimeUnit.SECONDS));
                    check(track.state==AudioTrack.PLAYSTATE_PLAYING && track.volume==0
                            && track.released.getCount()!=0);
                    focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
                    if(track.volume!=0)
                        throw new AssertionError("focus gain unmuted the EOF tail before the playback head drained");
                    check(socket.closed && s.audio.held==null);
                    track.stall=false;
                    break;
                }
                stopped(socket);
                focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
                check(track.released.await(3,TimeUnit.SECONDS));
                check(HostSocket.connections==connects && track.plays==plays);
                if(!Handler.queue.isEmpty())throw new AssertionError("pending lifecycle callback after notification end "+end);
                Kernel.boot++;
            }
            for(int mode:new int[]{AudioManager.MODE_IN_CALL,AudioManager.MODE_IN_COMMUNICATION}){
                HostSocket socket=music(10);a.hide();confirm(socket);
                AudioFocusRequest focus=s.audio.held;
                s.audio.mode=mode;
                focus.listener.accept(AudioManager.AUDIOFOCUS_LOSS_TRANSIENT);
                stopped(socket);
                s.audio.mode=AudioManager.MODE_NORMAL;
                focus.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
                check(socket.closed);
                Kernel.boot++;
            }
            HostSocket old=music(10);a.hide();confirm(old);
            AudioFocusRequest stale=s.audio.held;
            a.enter();event().run();
            a.hide();confirm(old);
            stale.listener.accept(AudioManager.AUDIOFOCUS_LOSS_TRANSIENT);
            stale.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
            old.write(4,2);
            check(AudioTrack.current.volume==1 && AudioTrack.current.lastSample==4);
            s.onTaskRemoved(new Intent(MainActivity.class));stopped(old);Kernel.boot++;
            HostSocket hidden=music(10);a.hide();confirm(hidden);
            AudioFocusRequest interrupted=s.audio.held;
            interrupted.listener.accept(AudioManager.AUDIOFOCUS_LOSS_TRANSIENT);
            HostSocket panel=music(1);
            check(hidden.closed && s.audio.held==null && AudioTrack.current.frames==0);
            interrupted.listener.accept(AudioManager.AUDIOFOCUS_GAIN);
            panel.write(3,1);check(AudioTrack.current.frames==0);
            panel.write(-2,1);panel.write(4,1); // Only a new, explicit input burst rearms playback.
            check(AudioTrack.current.lastSample==4 && AudioTrack.current.volume==1);
            s.power.interactive=true;a.hide();stopped(panel);s.power.interactive=false;Kernel.boot++;
        }
        check(Handler.queue.isEmpty() && Handler.delayed.isEmpty());
        System.out.println("Notification audio passed: foreground, transient/duck/gain, locked/waking, media FGS, both mixer modes, pause/EOF/permanent/call/power/generation/exit, stale gains and unlock during loss");
    }
    static void tests()throws Exception{
        // Two provisional checks can be inherited before either resolves.
        // Idle terminates the chain in either publishing order. A normal
        // result alone must preserve the unresolved older interruption.
        for(int i=0;i<3;i++){
            AudioLink.Burst before=new AudioLink.Burst(Kernel.boot,true);
            AudioLink.Burst during=new AudioLink.Burst(Kernel.boot,true);
            AudioLink.Interruption inherited=new AudioLink.Interruption(during,s.audio);
            if(i==0)during.finishIdle();
            during.finishCheck(before);
            if(i==1)during.finishIdle();
            check(inherited.forBoot(Kernel.boot)==(i==2?before:null));
            before.checked.countDown();
            check(inherited.forBoot(Kernel.boot)==(i==2?before:null));
        }
        for(int denial=0;denial<=2;denial++){
            Process.reject=denial;
            Process.calls.clear();
            HostSocket off=music(120); // no running service
            check(Process.calls.equals(denial==0?java.util.Arrays.asList(-19):java.util.Arrays.asList(-19,-16)));
            check(AudioTrack.current.frames>0);
            a.hide();stopped(off);
            Writer writer=new Writer();
            byte[] touch={1,2,3,4};
            writer.outbox.enqueueInput(false,0,touch);
            Process.calls.clear();
            writer.writeLoop();
            check(Process.calls.equals(java.util.Arrays.asList(-8)));
            check(java.util.Arrays.equals(touch,writer.socket.sent.toByteArray()));
        }
        Process.reject=0;
        System.out.println("Relay priority passed: urgent, fallback and denial preserve PCM and input");
        s.startTest();
        swipe();
        effects();
        screenExit();
        for(int i=0;i<7;i++){
            s.power.interactive=i==0; s.power.saver=i==1; s.power.idle=i==2;
            a.finish=i==3; a.changing=i==4; a.mac=i==5; a.watch=i==6;
            HostSocket f=music(120); a.hide();stopped(f);
        }
        a.watch=false;
        for(int i=0;i<2;i++){
            s.audio.deny=i==0; s.deny=i==1;
            HostSocket f=music(120);a.hide();f.chunks.add(1);event().run();stopped(f);
            Kernel.boot++;
        }
        s.deny=false;s.audio.deny=false;
        int requests=s.audio.requests;
        HostSocket shortSound=music(1);a.hide();shortSound.chunks.add(-2);event().run();stopped(shortSound);
        HostSocket zeros=music(0);zeros.write(0,140);a.hide();stopped(zeros);
        HostSocket paused=music(120);paused.write(-2,1);a.hide();stopped(paused);
        HostSocket recent=music(120);SystemClock.now+=60;a.hide();stopped(recent);
        HostSocket stale=music(120);stale.write(0,25);a.hide();stopped(stale);
        HostSocket halted=music(120);AudioTrack.current.stop();a.hide();stopped(halted);
        HostSocket drain=music(120);AudioTrack.current.stall=true;drain.write(-2,1);a.hide();stopped(drain);
        HostSocket tail=music(120);a.hide();tail.write(0,24);tail.chunks.add(0);event().run();stopped(tail);
        HostSocket expired=music(1);a.hide();expired.chunks.add(1);
        Runnable stalled=event(), timeout=event();
        stalled.run();timeout.run();stopped(expired);
        HostSocket waking=music(1);AudioLink pending=a.sound;a.hide();waking.chunks.add(1);
        Runnable request=event();
        s.power.interactive=true;
        s.receiver.onReceive(s,new Intent("unlock"));request.run();
        a.enter();waking.waitForRead();Handler.delayed.remove().run();
        check(!waking.closed && a.sound==pending);a.hide();stopped(waking);
        s.power.interactive=false;
        check(s.audio.requests==requests);
        HostSocket quiet=music(120);quiet.write(0,6);a.hide();confirm(quiet);
        quiet.chunks.add(-2);event().run();stopped(quiet);
        requests=s.audio.requests;
        HostSocket immediate=music(1);a.hide();confirm(immediate);
        AudioTrack playing=AudioTrack.current;
        // Wake to a secure lock screen, before USER_PRESENT or onStart.
        s.power.interactive=true;immediate.write(2,1);
        check(!immediate.closed && s.audio.held!=null && Handler.delayed.isEmpty());
        s.power.interactive=false;
        immediate.write(0,3000);check(playing.lastSample==0);immediate.write(2,10);
        check(playing==AudioTrack.current && playing.lastSample==2 && s.audio.requests==requests+1);
        immediate.chunks.add(-2);event().run();stopped(immediate);
        HostSocket stoppedTrack=music(1);a.hide();confirm(stoppedTrack);AudioTrack.current.stop();
        stoppedTrack.chunks.add(0);event().run();stopped(stoppedTrack);
        HostSocket early=music(1);a.hide();confirm(early);s.audio.held.listener.accept(AudioManager.AUDIOFOCUS_LOSS);stopped(early);
        s.audio.mode=AudioManager.MODE_IN_CALL;
        HostSocket idle=music(1);idle.write(-2,1);check(AudioTrack.current.frames==0);
        s.audio.mode=AudioManager.MODE_NORMAL;
        s.power.interactive=true;a.hide();stopped(idle);s.power.interactive=false;
        HostSocket fresh=music(1);check(AudioTrack.current.frames>0);
        a.hide();confirm(fresh);s.audio.held.listener.accept(AudioManager.AUDIOFOCUS_LOSS);stopped(fresh);
        HostSocket restarted=music(1,true);check(AudioTrack.current.frames>0);
        a.hide();confirm(restarted);s.audio.held.listener.accept(AudioManager.AUDIOFOCUS_LOSS);stopped(restarted);
        s.audio.mode=AudioManager.MODE_IN_CALL;
        HostSocket busy=music(1,true);check(AudioTrack.current.frames==0);
        busy.write(-2,1);busy.write(1,1);check(AudioTrack.current.frames==0);
        s.audio.mode=AudioManager.MODE_NORMAL;
        s.power.interactive=true;a.hide();stopped(busy);s.power.interactive=false;
        HostSocket interrupted=music(1);check(AudioTrack.current.frames==0);
        interrupted.write(-2,1);interrupted.write(1,1);check(AudioTrack.current.frames>0);
        // Reopen before getMode returns. Vary the observed mode and whether
        // the successor has already encountered another interruption.
        for(int i=0;i<3;i++){
            a.hide();confirm(interrupted);
            s.audio.mode=AudioManager.MODE_IN_CALL;
            s.audio.held.listener.accept(-2);stopped(interrupted);
            HostSocket retiring=music(1);retiring.write(-2,1);
            if(i!=0)s.audio.mode=AudioManager.MODE_NORMAL;
            s.audio.pauseModeRead=true;
            retiring.chunks.add(1);
            HostSocket next;
            try {
                check(s.audio.observed.tryAcquire(3,TimeUnit.SECONDS));
                s.power.interactive=true;a.hide();stopped(retiring);s.power.interactive=false;
                s.audio.mode=AudioManager.MODE_NORMAL;
                next=music(1);check(AudioTrack.current.frames==0);
                if(i==1)next.fragment(4,1);
                if(i==2){
                    next.write(-2,1);
                    s.audio.mode=AudioManager.MODE_IN_CALL;
                    next.write(1,1);check(AudioTrack.current.frames==0);
                    s.audio.mode=AudioManager.MODE_NORMAL;
                }
            } finally {
                s.audio.resume.release();
            }
            s.audio.modeReader.join(3000);check(!s.audio.modeReader.isAlive());
            if(i==1)next.fragment(5,3);
            next.write(2,1);
            if(i!=1){
                check(AudioTrack.current.frames==0);
                next.write(-2,1);next.write(2,1);
            }
            check(AudioTrack.current.frames>0 && AudioTrack.current.lastSample==2);
            interrupted=next;
        }
        s.power.interactive=true;a.hide();stopped(interrupted);s.power.interactive=false;
        // Pause the old reader at a frame-aligned timeout until its
        // replacement has inherited the very same interrupted burst.
        for(int i=0;i<3;i++){
            HostSocket song=music(1);a.hide();confirm(song);
            s.audio.held.listener.accept(AudioManager.AUDIOFOCUS_LOSS);stopped(song);
            HostSocket previous=music(1);check(AudioTrack.current.frames==0);
            previous.chunks.add(-3);
            HostSocket replacement;
            try {
                check(previous.idleObserved.tryAcquire(3,TimeUnit.SECONDS));
                s.power.interactive=true;a.hide();stopped(previous);s.power.interactive=false;
                replacement=music(1);check(AudioTrack.current.frames==0);
                if(i!=0){
                    // The old idle can arrive after a new call, including
                    // when the successor hasn't seen an idle of its own.
                    if(i==1)replacement.write(-2,1);
                    s.audio.mode=AudioManager.MODE_IN_CALL;
                    replacement.write(3,1);check(AudioTrack.current.frames==0);
                }
            } finally {
                previous.publishIdle.release();
            }
            previous.idleReader.join(3000);check(!previous.idleReader.isAlive());
            s.audio.mode=AudioManager.MODE_NORMAL;
            replacement.write(4,1);
            if(i!=0){
                check(AudioTrack.current.frames==0);
                replacement.write(-2,1);replacement.write(4,1);
            }
            check(AudioTrack.current.frames>0 && AudioTrack.current.lastSample==4);
            replacement.write(-2,1);check(AudioTrack.current.state==1);
            replacement.write(5,1);check(AudioTrack.current.lastSample==5);
            s.power.interactive=true;a.hide();stopped(replacement);s.power.interactive=false;
        }
        // A returned track can have queued frames even though it no longer
        // qualifies for a new handoff. Exercise both orders around reclaim.
        for(int i=0;i<2;i++){
            HostSocket draining=music(0);
            // Freeze the playback head before it can consume the first write.
            AudioTrack.current.stall=true;
            draining.write(1,1);a.hide();confirm(draining);
            AudioFocusRequest loss=s.audio.held;
            if(i==0)draining.write(-2,1);
            Handler.queue.add(()->loss.listener.accept(-2));
            a.enter();
            if(i==1)draining.write(-2,1);
            check(AudioTrack.current.frames>0 && AudioTrack.current.state==3);
            event().run();event().run();
            draining.write(3,1);
            check(AudioTrack.current.frames==0 && AudioTrack.current.state==2);
            AudioTrack.current.stall=false;
            draining.write(-2,1);draining.write(4,1);
            check(AudioTrack.current.lastSample==4 && AudioTrack.current.state==3);
            s.power.interactive=true;a.hide();stopped(draining);s.power.interactive=false;
        }
        // Cleanup is posted, but has not reached the main thread yet.
        HostSocket ended=music(1);a.hide();confirm(ended);
        AudioFocusRequest lateLoss=s.audio.held;
        ended.chunks.add(-2);Runnable cleanup=event();
        lateLoss.listener.accept(-2);cleanup.run();stopped(ended);
        // A local output error doesn't establish an idle in the guest mix.
        for(int i=0;i<2;i++){
            HostSocket failed=music(1);a.hide();confirm(failed);
            AudioFocusRequest focus=s.audio.held;
            Handler.queue.add(()->focus.listener.accept(-2));
            a.enter();
            AudioTrack bad=AudioTrack.current;
            HostSocket recovered=HostSocket.current=new HostSocket();
            bad.failWrite=true;failed.chunks.add(3);
            check(bad.released.await(3,TimeUnit.SECONDS));
            if(i==1)Kernel.boot++;
            event().run();event().run();
            recovered.waitForRead();recovered.write(4,1);
            if(i==0){
                check(AudioTrack.current.frames==0);
                recovered.write(-2,1);recovered.write(4,1);
            }
            check(AudioTrack.current.frames>0 && AudioTrack.current.lastSample==4);
            s.power.interactive=true;a.hide();stopped(recovered);s.power.interactive=false;
        }
        HostSocket returning=music(1);a.hide();confirm(returning);
        AudioFocusRequest revoked=s.audio.held;
        Handler.queue.add(()->revoked.listener.accept(-2));
        a.enter();event().run();event().run();
        returning.write(3,1);check(AudioTrack.current.frames==0 && s.audio.held==null);
        returning.write(-2,1);returning.write(4,1);
        check(AudioTrack.current.frames>0 && AudioTrack.current.lastSample==4);
        a.hide();confirm(returning);a.enter();event().run();
        Kernel.boot++;a.sound.start(a,AudioLink.socketPath(a));
        HostSocket reconnected=HostSocket.current=new HostSocket();
        returning.chunks.add(-1);reconnected.waitForRead();reconnected.write(1,1);
        a.hide();confirm(reconnected);
        reconnected.chunks.add(-2);event().run();stopped(reconnected);
        HostSocket call=music(10);a.hide();confirm(call);
        AudioFocusRequest lost=s.audio.held;
        s.audio.mode=AudioManager.MODE_IN_CALL;
        lost.listener.accept(-2);stopped(call);lost.listener.accept(1);
        HostSocket back=music(10);check(a.sound.outputLatencyMs()==0 && AudioTrack.current.frames==0);
        back.write(-2,1);back.write(1,10);check(AudioTrack.current.frames==0);
        s.audio.mode=AudioManager.MODE_NORMAL;back.write(1,10);check(AudioTrack.current.frames==0);
        back.write(-2,1);back.write(1,1);check(a.sound.outputLatencyMs()>0);
        a.hide();confirm(back);lost.listener.accept(-1);check(!back.closed);
        s.audio.held.listener.accept(-1);stopped(back);
        HostSocket after=music(10);check(AudioTrack.current.frames==0);a.hide();stopped(after);
        // Reopen repeatedly before idle. A timeout inside a 4-byte stereo
        // frame must not rearm playback or clear the interruption.
        for(int split=1;split<4;split++){
            HostSocket retry=music(1);check(AudioTrack.current.frames==0);
            retry.fragment(3,split);retry.write(-2,1);retry.fragment(4,4-split);
            retry.fragment(5,4);check(AudioTrack.current.frames==0);
            if(split==3){
                retry.write(-2,1);retry.fragment(6,4);
                check(AudioTrack.current.frames>0 && AudioTrack.current.lastSample==6);
            }
            s.power.interactive=true;a.hide();stopped(retry);s.power.interactive=false;
        }
        HostSocket fast=music(1);AudioLink originalFast=a.sound;a.hide();
        fast.chunks.add(1);Runnable late=event();
        synchronized(originalFast){
            a.enter();check(a.sound==originalFast);a.hide();
        }
        late.run();check(s.audio.held==null);event().run();fast.waitForRead();check(s.audio.held!=null);
        s.power.interactive=true;
        s.receiver.onReceive(s,new Intent("unlock"));
        a.enter();event().run();check(a.sound==originalFast && s.audio.held==null);
        s.power.interactive=false;a.hide();confirm(fast);Handler.delayed.remove().run();check(!fast.closed);
        fast.chunks.add(-1);event().run();stopped(fast);
        for(int i=0;i<13;i++){
            HostSocket socket=music(120);
            AudioLink original=a.sound;
            int connections=HostSocket.connections;
            a.hide();
            confirm(socket);
            socket.write(2,130);
            AudioFocusRequest old=s.audio.held;
            a.enter();event().run();check(a.sound==original && s.audio.held==null && s.type==1);
            old.listener.accept(-1); // after intentional release
            a.sound.start(a,AudioLink.socketPath(a));
            socket.write(2,2);check(HostSocket.connections==connections);
            a.hide();confirm(socket);old.listener.accept(-1);check(!socket.closed); // stale loss after second handoff
            s.onTaskRemoved(new Intent(Context.class));check(!socket.closed);
            switch(i){
            case 0:case 1:case 2:
                if(i!=0)s.audio.mode=AudioManager.MODE_IN_CALL;
                s.audio.held.listener.accept(-1-i);
                s.audio.mode=AudioManager.MODE_NORMAL;
                break;
            case 3:s.receiver.onReceive(s,new Intent("noisy"));break;
            case 4:s.power.saver=true;s.receiver.onReceive(s,new Intent("save"));s.power.saver=false;break;
            case 5:s.onTaskRemoved(new Intent(MainActivity.class));break;
            case 6:Kernel.boot++;a.enter();check(a.sound!=original);a.hide();break;
            case 7:case 8:case 9:
                if(i==9) Kernel.boot++;
                socket.chunks.add(i==7?-2:i==8?-1:1);
                event().run();
                break;
            case 10:s.power.idle=true;s.receiver.onReceive(s,new Intent("idle"));s.power.idle=false;break;
            case 11:s.receiver.onReceive(s,new Intent("unlock"));Handler.delayed.remove().run();break;
            case 12:BackgroundService.stop();break;
            }
            stopped(socket);check(HostSocket.connections==connections);
            Kernel.boot++;
        }
        check(Handler.queue.isEmpty() && Handler.delayed.isEmpty());
        System.out.println("ScreenOffAudio passed: 10ms start/tail, 60ms/30s silent PCM, partial frames, repeated reopen, call idle, boot change, reader retirement (call, normal, later call), inherited idle, independent loss with/without idle, pause/resume, queued focus loss, drain before/after reclaim, late loss after end, terminal idle, write failure recovery, boot reconnect, lock/unlock, power, exit");
    }
    public static void main(String[] args)throws Exception{
        if(args.length>0 && args[0].equals("notification-mode")){
            try{notificationModes();}catch(Throwable e){e.printStackTrace();System.exit(1);}
            return;
        }
        if(args.length>0 && args[0].equals("notification")){
            notification();
            return;
        }
        if(args.length>0){
            s.startTest();s.optIn=true;
            s.onTaskRemoved(new Intent(MainActivity.class));Installer.tasks.remove().run();
            check(Kernel.stops==0);
            System.out.println("Swipe kept session: "+args[0]);
            return;
        }
        Thread t=new Thread(() -> {
            try{tests();}catch(Throwable e){e.printStackTrace();System.exit(1);}
        });
        t.setDaemon(true);t.start();t.join(20000);check(!t.isAlive());
    }
}
"""


def main():
    settings = (PANEL / "SettingsActivity.java").read_text(encoding="utf-8")
    cancel = settings.index("if (!checked) BackgroundService.cancelRemoval();")
    assert cancel < settings.index("prefs.edit().putBoolean(BackgroundService.STOP_ON_REMOVE, checked)")
    activity = (PANEL / "MainActivity.java").read_text(encoding="utf-8")
    begin = activity.index("final AudioLink startSound")
    start = activity[begin:activity.index("sound = startSound;", begin) + len("sound = startSound;")]
    end = activity.index("if (sound != null)")
    stop = activity[end:activity.index("}", activity.index("sound = null;", end)) + 1]
    audio = (PANEL / "AudioLink.java").read_text(encoding="utf-8")
    panel = (PANEL / "PanelLink.java").read_text(encoding="utf-8")
    begin = panel.index("    private void writeLoop()")
    writer = panel[begin:panel.index("\n    }", begin) + 6].replace("private void", "void")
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
        installer = (PANEL / "Installer.java").read_text(encoding="utf-8")
        begin = installer.index("    static void afterPending(")
        after_pending = installer[begin:installer.index("\n    }", begin) + 6]
        jobs = Path(tmp) / "InstallJobs.java"
        outbox = Path(tmp) / "PanelOutbox.java"
        outbox.write_text((PANEL / "PanelOutbox.java").read_text().replace("package dev.idroid.panel;", ""))
        jobs.write_text((PANEL / "InstallJobs.java").read_text(encoding="utf-8")
                        .replace("package dev.idroid.panel;", ""), encoding="utf-8")
        src.write_text(HARNESS.replace("AFTER_PENDING", after_pending).replace("START_SOUND", start).replace("STOP_SOUND", stop)
                       .replace("PANEL_WRITE_LOOP", writer) + audio + service, encoding="utf-8")
        subprocess.run(["javac", "--release", "8", "-Xlint:-options", str(src), str(jobs), str(outbox)], check=True)
        # A separate process owns the daemon's POSIX locks (kernel/bsd_lock.cpp).
        import fcntl
        def run(*args):
            subprocess.run(["java", "-cp", tmp, "Test", *args], check=True, timeout=30, cwd=tmp)
        run("notification-mode")
        run("notification")
        gate = Path(tmp) / "guest/root/private/var/mobile/Media/iDroidInbox/.installer-lock"
        gate.parent.mkdir(parents=True)
        run("legacy installer")
        with gate.open("wb") as daemon:
            run("stale marker")
            fcntl.lockf(daemon, fcntl.LOCK_EX, 2, 0)
            run("daemon owns bundle mutation")
            fcntl.lockf(daemon, fcntl.LOCK_UN, 1, 0)
            run()  # Live daemon, no active mutation.


if __name__ == "__main__":
    main()
