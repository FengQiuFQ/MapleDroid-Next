// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ServiceInfo;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;

/**
 * Keeps the app's process, and with it iOS, running while the app is not on the screen: a
 * foreground service with a quiet notification. Without it the system ended the process
 * soon after the user went elsewhere (seen on the Galaxy S24 Ultra), so iOS's timers and
 * notifications stopped, and the next visit booted iOS again. Started once a boot has the
 * system running, while the app is in the foreground (a background start is refused), and
 * stopped when the system ends: a failed boot, its end, a shut down or a device switch.
 */
public final class BackgroundService extends Service {
    private static final String CHANNEL = "running";
    private static final int NOTIFICATION = 2;

    private static volatile BackgroundService running;
    private final Handler main = new Handler(Looper.getMainLooper());
    private Notification notification;
    private Playback playback;
    private volatile boolean stopping;

    static void start(Context c) {
        try {
            c.startForegroundService(new Intent(c, BackgroundService.class));
        } catch (RuntimeException e) {  // ForegroundServiceStartNotAllowedException, and the like
            Log.w("iDroid", "cannot keep iOS running in the background", e);
        }
    }

    /** The system has ended: the notification goes, and the process is no longer held. */
    static void stop() {
        BackgroundService s = running;
        if (s != null) {
            s.stopping = true;
            s.stopSelf();
        }
    }

    // Only the output socket moves between the panel and this already running
    // service. All ownership changes happen on the main thread.
    static boolean keepSpeaker(AudioLink link) {
        BackgroundService s = running;
        if (s == null || s.stopping || s.playback != null) return false;
        Playback p = s.new Playback(link);
        if (!p.allowed() || !link.hold(() -> s.main.post(p::stop))) return false;
        s.playback = p;
        try {
            if (p.begin()) return true;
        } catch (RuntimeException e) {
            Log.w("iDroid", "cannot continue screen-off audio", e);
        }
        p.stop();
        return false;
    }

    static AudioLink takeSpeaker(Context c) {
        BackgroundService s = running;
        Playback p = s != null ? s.playback : null;
        if (p != null) {
            if (!s.stopping && p.link.takeBack(AudioLink.socketPath(c))) {
                p.detach();
                return p.link;
            }
            p.stop();
        }
        return new AudioLink();
    }

    // One receiver/listener per handoff. A late callback must not stop the
    // same AudioLink after it returned to the panel and went off-screen again.
    private final class Playback extends BroadcastReceiver {
        final AudioLink link;
        final PowerManager power = getSystemService(PowerManager.class);
        AudioFocusRequest focus;
        boolean registered;

        Playback(AudioLink link) { this.link = link; }

        boolean allowed() {
            return power != null && !power.isInteractive() && !power.isPowerSaveMode() && !power.isDeviceIdleMode();
        }

        boolean begin() {
            foreground(true);
            AudioFocusRequest request = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                    .setWillPauseWhenDucked(true)
                    .setOnAudioFocusChangeListener(change -> {
                        if (change < 0) stop();
                    }, main).build();
            if (getSystemService(AudioManager.class).requestAudioFocus(request)
                    != AudioManager.AUDIOFOCUS_REQUEST_GRANTED) return false;
            focus = request;
            IntentFilter filter = new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY);
            filter.addAction(PowerManager.ACTION_POWER_SAVE_MODE_CHANGED);
            filter.addAction(PowerManager.ACTION_DEVICE_IDLE_MODE_CHANGED);
            filter.addAction(Intent.ACTION_USER_PRESENT);
            if (Build.VERSION.SDK_INT >= 33) registerReceiver(this, filter, RECEIVER_NOT_EXPORTED);
            else registerReceiver(this, filter);
            registered = true;
            return !stopping && allowed();
        }

        @Override public void onReceive(Context context, Intent intent) {
            String action = intent.getAction();
            if (AudioManager.ACTION_AUDIO_BECOMING_NOISY.equals(action)
                    || Intent.ACTION_USER_PRESENT.equals(action)
                    || power.isPowerSaveMode() || power.isDeviceIdleMode()) stop();
        }

        void stop() {
            if (playback != this) return;
            link.stop();
            detach();
        }

        void detach() {
            playback = null;
            if (registered) unregisterReceiver(this);
            if (focus != null) getSystemService(AudioManager.class).abandonAudioFocusRequest(focus);
            if (!stopping) {
                try {
                    foreground(false);
                } catch (RuntimeException e) {
                    Log.w("iDroid", "cannot restore guest service type", e);
                }
            }
        }
    }

    private void foreground(boolean playback) {
        if (Build.VERSION.SDK_INT >= 29) {
            int type = Build.VERSION.SDK_INT >= 34 ? ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE : 0;
            if (playback) type |= ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK;
            startForeground(NOTIFICATION, notification, type);
        } else startForeground(NOTIFICATION, notification);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        stopping = false;
        running = this;
        CharSequence title = Device.current(this).words(getString(R.string.running_title));
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, getString(R.string.running_channel),
                NotificationManager.IMPORTANCE_LOW));  // (MIN makes the system add a louder notice)
        PendingIntent open = PendingIntent.getActivity(this, 0,
                new Intent(this, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
                PendingIntent.FLAG_IMMUTABLE);
        notification = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_launcher_monochrome)
                .setContentTitle(title)
                .setContentText(getString(R.string.running_text))
                .setContentIntent(open)
                .setOngoing(true)
                .build();
        foreground(playback != null);
        // Not restarted by the system: a new process has no system running until a boot.
        return START_NOT_STICKY;
    }

    @Override
    public void onTaskRemoved(Intent rootIntent) {
        if (playback != null && rootIntent != null
                && new ComponentName(this, MainActivity.class).equals(rootIntent.getComponent()))
            playback.stop();
    }

    @Override
    public void onDestroy() {
        stopping = true;
        if (playback != null) playback.stop();
        if (running == this) running = null;
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
