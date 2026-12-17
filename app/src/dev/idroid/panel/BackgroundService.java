// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.ActivityManager;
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

import java.util.concurrent.atomic.AtomicReference;

/**
 * Keeps the app's process, and with it iOS, running while the app is not on the screen: a
 * foreground service with a quiet notification. Without it the system ended the process
 * soon after the user went elsewhere (seen on the Galaxy S24 Ultra), so iOS's timers and
 * notifications stopped, and the next visit booted iOS again. Started once a boot has the
 * system running, while the app is in the foreground (a background start is refused), and
 * stopped when the system ends: a failed boot, its end, a shut down or a device switch.
 */
public final class BackgroundService extends Service {
    static final String STOP_ON_REMOVE = "stopPhoneOnTaskRemoval";
    private static final String CHANNEL = "running";
    private static final int NOTIFICATION = 2;

    private static volatile BackgroundService running;
    private final Handler main = new Handler(Looper.getMainLooper());
    private Notification notification;
    private Playback playback;
    private AudioLink.Interruption interrupted;
    private volatile boolean stopping;
    private final AtomicReference<Object> pendingRemoval = new AtomicReference<>();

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
        if (!p.allowed() || !link.hold(() -> s.main.post(p::begin), () -> s.main.post(p::stop))) return false;
        s.playback = p;
        try {
            p.listen();
            return true;
        } catch (RuntimeException e) {
            Log.w("iDroid", "cannot continue screen-off audio", e);
        }
        p.stop();
        return false;
    }

    static void cancelRemoval() {
        BackgroundService s = running;
        if (s != null) s.pendingRemoval.set(null);
    }

    static AudioLink takeSpeaker(Context c) {
        // Invalidate a deferred swipe even if the boot thread is waiting for Kernel.class.
        cancelRemoval();
        BackgroundService s = running;
        Playback p = s != null ? s.playback : null;
        if (p != null) {
            if (p.transientLoss || p.audio.getMode() != AudioManager.MODE_NORMAL) {
                p.interrupt();
            } else if (!s.stopping && p.link.takeBack(AudioLink.socketPath(c), p.focus)) {
                // Let focus losses already queued on this handler run before
                // abandoning the request. A later handoff has its own identity.
                if (p.focus != null) s.main.post(p::releaseFocus);
                p.detach();
                return p.link;
            } else {
                p.stop();
            }
        }
        AudioLink link = new AudioLink();
        if (s != null) {
            AudioManager audio = s.getSystemService(AudioManager.class);
            AudioLink.Burst pending = s.interrupted == null ? null : s.interrupted.forBoot(Kernel.generation());
            if (pending != null || audio.getMode() != AudioManager.MODE_NORMAL) {
                s.interrupted = new AudioLink.Interruption(pending, audio);
                link.skipInterruptedBurst(s.interrupted);
            } else {
                s.interrupted = null;
            }
        }
        return link;
    }

    // One receiver/listener per handoff. A late callback must not stop the
    // same AudioLink after it returned to the panel and went off-screen again.
    private final class Playback extends BroadcastReceiver {
        final AudioLink link;
        final PowerManager power = getSystemService(PowerManager.class);
        final AudioManager audio = getSystemService(AudioManager.class);
        final int boot = Kernel.generation();
        AudioFocusRequest focus;
        boolean registered, transientLoss;
        Runnable removeModeListener;
        final Runnable modeCheck = this::checkMode;

        Playback(AudioLink link) { this.link = link; }

        boolean allowed() {
            return power != null && !power.isInteractive() && !power.isPowerSaveMode() && !power.isDeviceIdleMode();
        }

        void listen() {
            IntentFilter filter = new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY);
            filter.addAction(PowerManager.ACTION_POWER_SAVE_MODE_CHANGED);
            filter.addAction(PowerManager.ACTION_DEVICE_IDLE_MODE_CHANGED);
            // Waking to the lock screen keeps an established stream playing.
            // Only an actual unlock starts the bounded return to the panel.
            filter.addAction(Intent.ACTION_USER_PRESENT);
            if (Build.VERSION.SDK_INT >= 33) registerReceiver(this, filter, RECEIVER_NOT_EXPORTED);
            else registerReceiver(this, filter);
            registered = true;
            if (Build.VERSION.SDK_INT >= 31) {
                AudioManager.OnModeChangedListener listener = this::modeChanged;
                audio.addOnModeChangedListener(command -> main.post(command), listener);
                removeModeListener = () -> audio.removeOnModeChangedListener(listener);
            }
        }

        void modeChanged(int mode) {
            // A call can start while the same transient focus loss is already
            // active, without Android delivering another focus callback.
            if (playback == this && focus != null && transientLoss && mode != AudioManager.MODE_NORMAL)
                interrupt();
        }

        void checkMode() {
            if (playback != this || !transientLoss) return;
            modeChanged(audio.getMode());
            if (playback == this && transientLoss) main.postDelayed(modeCheck, 100);
        }

        void begin() {
            if (playback != this || !link.awaitingFocus()) return;
            try {
                // The screen may already be waking. Let onStart take the
                // pending link back within the reader's bounded wait.
                if (power.isInteractive()) return;
                if (stopping || !allowed()) stop();
                else if (audio.getMode() != AudioManager.MODE_NORMAL || !requestFocus()) interrupt();
                else if (stopping || !allowed() || !link.confirm()) stop();
            } catch (RuntimeException e) {
                Log.w("iDroid", "cannot continue screen-off audio", e);
                stop();
            }
        }

        boolean requestFocus() {
            foreground(true);
            AudioFocusRequest request = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                    .setWillPauseWhenDucked(true)
                    .setOnAudioFocusChangeListener(this::focusChanged, main).build();
            if (audio.requestAudioFocus(request) != AudioManager.AUDIOFOCUS_REQUEST_GRANTED) return false;
            focus = request;
            return true;
        }

        void focusChanged(int change) {
            if (focus == null) return;
            if (playback != this) {
                // A loss queued before the panel reclaimed the link still
                // belongs to that exact request, as in the terminal path.
                if (change < 0) interrupt();
                return;
            }
            if (stopping || boot != Kernel.generation()
                    || power.isPowerSaveMode() || power.isDeviceIdleMode()) {
                stop();
            } else if (change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT
                    || change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK) {
                if (audio.getMode() != AudioManager.MODE_NORMAL) interrupt();
                else {
                    // Older Android versions have no mode listener. Poll only
                    // for the retained transient session, not on every PCM write.
                    if (!transientLoss && Build.VERSION.SDK_INT < 31) main.postDelayed(modeCheck, 100);
                    transientLoss = true;
                    link.setFocusVolume(change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK
                            ? AudioLink.DUCK_VOLUME : 0f);
                }
            } else if (change == AudioManager.AUDIOFOCUS_GAIN && transientLoss) {
                // A notification can light the secure lock screen. Interactive
                // state is not an unlock and must not filter this gain.
                if (audio.getMode() != AudioManager.MODE_NORMAL) interrupt();
                else {
                    transientLoss = false;
                    main.removeCallbacks(modeCheck);
                    link.setFocusVolume(1f);
                }
            } else if (change < 0) {
                interrupt();
            }
        }

        @Override public void onReceive(Context context, Intent intent) {
            String action = intent.getAction();
            if (AudioManager.ACTION_AUDIO_BECOMING_NOISY.equals(action)) interrupt();
            else if (power.isPowerSaveMode() || power.isDeviceIdleMode()) stop();
            else if (Intent.ACTION_USER_PRESENT.equals(action)) {
                // Unlock can beat onStart. Allow the panel to take back this
                // exact handoff, but don't leave it playing behind another app.
                main.postDelayed(this::stop, AudioLink.HANDOFF_MS);
            }
        }

        void interrupt() {
            AudioLink.Interruption loss = new AudioLink.Interruption(new AudioLink.Burst(boot, false), audio);
            if (playback == this) {
                if (link.stop()) interrupted = loss;
                release();
            } else if (link.finishReturn(focus, loss)) {
                interrupted = loss;
            }
        }

        void stop() {
            if (playback != this) return;
            link.stop();
            release();
        }

        void release() {
            if (focus != null) releaseFocus();
            detach();
        }

        void releaseFocus() {
            link.finishReturn(focus, null);
            audio.abandonAudioFocusRequest(focus);
            focus = null;
        }

        void detach() {
            playback = null;
            main.removeCallbacks(modeCheck);
            if (removeModeListener != null) {
                removeModeListener.run();
                removeModeListener = null;
            }
            if (registered) unregisterReceiver(this);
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
        foreground(playback != null && playback.focus != null);
        // Not restarted by the system: a new process has no system running until a boot.
        return START_NOT_STICKY;
    }

    @Override
    public void onTaskRemoved(Intent rootIntent) {
        // Settings has its own task. Removing it must never end the guest.
        ComponentName panel = new ComponentName(this, MainActivity.class);
        if (rootIntent == null || !panel.equals(rootIntent.getComponent())) return;
        if (playback != null) playback.stop();
        if (!stopOnRemoval()) return;
        int removed = Kernel.generation();
        Object removal = new Object();
        pendingRemoval.set(removal);
        Context app = getApplicationContext();
        Installer.afterPending(() -> {
            synchronized (Kernel.class) {
                if (Kernel.generation() != removed || !stopOnRemoval()) return;
                // A reattached guest has no BootStats. Verify its live panel under the boot lock.
                if (Kernel.stats == null && !Kernel.panelAnswers(app)) return;
                new InstallJobs(Device.PHONE.home(app)).whileGuestIdle(() -> {
                    if (!stopOnRemoval() || !panelGone(app, panel)) return;
                    Kernel.restart(app, () -> {
                        // A task that predates this check may still be awaiting onStart.
                        // Keep the token revocable through the system query and preference
                        // read. Only the final CAS commits shutdown under both boot locks.
                        return Kernel.generation() == removed && pendingRemoval.get() == removal
                                && panelGone(app, panel) && stopOnRemoval()
                                && pendingRemoval.compareAndSet(removal, null);
                    });
                });
            }
        });
    }

    private static boolean panelGone(Context app, ComponentName panel) {
        try {
            ActivityManager am = app.getSystemService(ActivityManager.class);
            for (ActivityManager.AppTask task : am.getAppTasks()) {
                Intent base = task.getTaskInfo().baseIntent;
                if (base == null || base.getComponent() == null || panel.equals(base.getComponent())) return false;
            }
            return true;
        } catch (RuntimeException e) {
            return false;  // Cannot verify that the panel is gone.
        }
    }

    private boolean stopOnRemoval() {
        return running == this && !stopping && Device.current(this) == Device.PHONE
                && getSharedPreferences("panel", MODE_PRIVATE).getBoolean(STOP_ON_REMOVE, false)
                && !DownloadService.running() && !Installer.busy();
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
