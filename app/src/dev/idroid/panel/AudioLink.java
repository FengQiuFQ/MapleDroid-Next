// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTimestamp;
import android.media.AudioTrack;
import android.os.Build;
import android.os.Process;
import android.util.Log;

import java.io.DataInputStream;
import java.io.File;
import java.io.IOException;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * The client end of ikernel's audio link (kernel/hostlink.h): what the phone's speaker
 * plays, played on this device. The link is up once the phone's audio server is, and sends
 * samples only while something plays there. Reconnects for as long as it runs.
 *
 * The AudioTrack is stopped while silent so AudioFlinger does not starve
 * and accumulate idle underruns, uses low-latency mode with a compact jitter buffer, and
 * publishes its live output latency so HapticLink can align concurrent haptics with the
 * acoustic output.
 */
final class AudioLink {
    private static final String TAG = "iDroidAudio";
    private static final int FORMAT = 0x55414449;  // 'IDAU'
    /** Silence after the last received PCM chunk before stopping the track to avoid underruns. */
    private static final int IDLE_MS = 50;
    /** Target jitter cushion ahead of the playback head: absorbs a 21.3 ms guest IO cycle. */
    private static final int TARGET_MS = 25;
    /** Requested track capacity, subject to Android's minimum. */
    private static final int BUFFER_MS = 60;
    /** Discard oldest queued stream frames if total lag exceeds this threshold. */
    private static final int MAX_LAG_MS = 120;
    /** Upper bound on reported audio-to-haptic sync delay. */
    private static final int MAX_SYNC_MS = 250;
    /** Maximum wait for the panel/service handoff, never on the UI thread. */
    static final int HANDOFF_MS = 250;
    /** Conservative initial HAL output latency estimate until AudioTrack.getTimestamp locks in. */
    private static final int DEFAULT_HAL_MS = 25;
    /** Notification attenuation for this track, without changing Android's stream volume. */
    static final float DUCK_VOLUME = 0.2f;
    static final String AUDIO_EFFECTS = "audio-effects";

    private volatile boolean running = true;
    private boolean started;
    private File path;
    private volatile HostSocket socket;
    private Thread thread;
    private android.content.SharedPreferences phoneSettings;
    private volatile int latencyMs;
    private int boot;
    private AudioTrack active;
    private AudioTrack output;
    private float focusVolume = 1f;
    private boolean eofDraining;
    private long lastSound, lastWrite;
    private Runnable onData, onEnd;
    private Interruption interrupted;
    private AudioFocusRequest returning;
    private volatile Interruption returnLoss;

    // Replacements inherit the exact burst, including a late aligned idle.
    // A later interruption gets its own burst and cannot be released by it.
    static final class Burst {
        final int boot;
        final CountDownLatch checked;
        final AtomicInteger readers = new AtomicInteger();
        Burst previous;
        volatile boolean complete;
        volatile boolean idle;

        Burst(int boot, boolean checking) {
            this.boot = boot;
            checked = new CountDownLatch(checking ? 1 : 0);
        }

        void finishCheck(Burst previous) {
            this.previous = previous;
            complete = true;
            checked.countDown();
        }

        void finishIdle() {
            // A normal mode query can still return and attach its predecessor.
            // No such result can undo an observed frame-aligned idle.
            idle = true;
            complete = true;
            checked.countDown();
        }
    }

    static final class Interruption {
        volatile Burst pending;
        final AudioManager audio;

        Interruption(Burst pending, AudioManager audio) {
            this.pending = pending;
            this.audio = audio;
        }

        Burst forBoot(int boot) {
            Burst burst = pending;
            // A normal mode result clears only its own provisional check.
            while (burst != null && burst.complete) {
                if (burst.idle) return null;
                burst = burst.previous;
            }
            return burst != null && burst.boot == boot ? burst : null;
        }
    }

    // Reopening the panel after an interruption must not restart the mix that
    // lost focus. Discard it through the next idle boundary, including on calls.
    synchronized void skipInterruptedBurst(Interruption interruption) {
        interrupted = interruption;
    }

    // Keep consuming the guest's live mix during a transient interruption.
    // Gain changes only this track's volume; it never starts or reconnects it.
    synchronized void setFocusVolume(float volume) {
        focusVolume = volume;
        if (output != null) output.setVolume(volume);
    }

    // EOF may leave a muted AudioTrack playing its already queued tail. Do not
    // make that tail audible when a later GAIN arrives.
    synchronized boolean restoreFocusVolume() {
        if (!running || eofDraining || returnLoss != null || boot != Kernel.generation()) return false;
        focusVolume = 1f;
        if (output != null) output.setVolume(1f);
        return true;
    }

    synchronized boolean hold(Runnable data, Runnable ended) {
        long now = android.os.SystemClock.elapsedRealtime();
        if (!running || boot != Kernel.generation() || active == null || returnLoss != null
                || active.getPlayState() != AudioTrack.PLAYSTATE_PLAYING
                || now - lastWrite >= IDLE_MS || now - lastSound >= HANDOFF_MS) return false;
        returning = null;
        onData = data;
        onEnd = ended;
        return true;
    }

    synchronized boolean awaitingFocus() {
        return running && onData != null && boot == Kernel.generation();
    }

    synchronized boolean confirm() {
        if (!running || boot != Kernel.generation() || onEnd == null) return false;
        onData = null;
        notifyAll();
        return true;
    }

    synchronized boolean takeBack(File current, AudioFocusRequest focus) {
        if (!current.equals(path) || !confirm()) return false;
        returning = focus;
        onEnd = null;
        return true;
    }

    // The main queue may already contain a loss for the reclaimed burst.
    synchronized boolean finishReturn(AudioFocusRequest focus, Interruption loss) {
        if (returning != focus || focus == null) return false;
        returning = null;
        // The track can still be playing its tail after it stops qualifying
        // for another handoff. endBurst() retires the request at actual stop.
        if (loss == null || !running || boot != Kernel.generation()) return false;
        returnLoss = loss;
        active = null;
        return true;
    }

    private static boolean audible(byte[] pcm, int length) {
        for (int i = 0; i < length; i++) if (pcm[i] != 0) return true;
        return false;
    }

    // A tail already queued before onStop is not a reason to take focus.
    // Require further sound in this same burst. Only the reader waits for
    // the main thread, before writing the first new audible frames.
    private synchronized boolean accept(AudioTrack track, boolean sound) throws InterruptedException {
        if (onEnd != null && (boot != Kernel.generation() || active != track
                || track.getPlayState() != AudioTrack.PLAYSTATE_PLAYING)) return false;
        if (onData == null) return running;
        long remaining = HANDOFF_MS - (android.os.SystemClock.elapsedRealtime() - lastSound);
        if (remaining <= 0) return false;
        if (!sound) return running;
        long deadline = System.nanoTime() + remaining * 1_000_000L;
        Runnable requested = null;
        while (running && onData != null) {
            long left = deadline - System.nanoTime();
            if (left <= 0) {
                endBurst(true);
                return false;
            }
            // The same link can return to the panel and be handed off again
            // before the reader gets to run after notifyAll().
            if (requested != onData) {
                requested = onData;
                requested.run();
            }
            wait(1 + left / 1_000_000L);
        }
        return running;
    }

    // A hidden speaker may finish its current burst, never reconnect or
    // start the next one. The callback only posts to the service's main thread.
    private synchronized void endBurst(boolean inputEnded) {
        // Output failure can leave the guest sending the same mix. Keep
        // queued focus loss effective across recovery of that connection.
        if (inputEnded) returning = null;
        if (returnLoss != null) {
            interrupted = returnLoss;
            returnLoss = null;
        }
        active = null;
        onData = null;
        if (onEnd != null) {
            running = false;
            onEnd.run();
            onEnd = null;
        }
    }

    /**
     * Current end-to-end speaker output latency in milliseconds while audio is actively playing,
     * or 0 while silent. Used by HapticLink to keep concurrent haptics aligned with sound.
     */
    int outputLatencyMs() {
        return latencyMs;
    }

    /** The socket a system serves the speaker on, beside the device's root (--audio-socket). */
    static File socketPath(android.content.Context c) {
        return new File(Kernel.home(c), "audio.sock");
    }

    synchronized void start(android.content.Context app, File path) {
        if (!running || started || path == null) return;
        if (app != null && Device.current(app) == Device.PHONE)
            phoneSettings = app.getSharedPreferences("panel", 0);
        this.path = path;
        started = true;
        thread = new Thread(this::run, "audio-link");
        thread.start();
    }

    // Report whether this stop interrupted a live service burst. A queued
    // loss can arrive between endBurst() and the main-thread cleanup.
    boolean stop() {
        HostSocket s;
        Thread t;
        boolean live;
        synchronized (this) {
            live = running && onEnd != null && boot == Kernel.generation();
            running = false;
            returning = null;
            onData = null;
            onEnd = null;
            s = socket;
            t = thread;
        }
        latencyMs = 0;
        if (s != null) {
            try { s.close(); } catch (IOException ignored) { }
        }
        if (t != null) t.interrupt();
        return live;
    }

    private static void raiseAudioPriority() {
        try {
            Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO);
        } catch (SecurityException | IllegalArgumentException e) {
            try {
                Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO);
            } catch (SecurityException | IllegalArgumentException ignored) {
            }
        }
    }

    private void run() {
        raiseAudioPriority();
        byte[] header = new byte[16];
        AudioTimestamp ts = new AudioTimestamp();
        while (running) {
            AudioTrack track = null;
            Burst observing = null;
            boolean failed = false;
            // A reclaimed foreground reader can reconnect after Kernel.boot
            // replaced the guest. Never relabel its existing socket.
            int connectingBoot = Kernel.generation();
            try (HostSocket s = HostSocket.connect(path)) {
                synchronized (this) {
                    if (!running) break;
                    if (connectingBoot != Kernel.generation()) continue;
                    if (boot != connectingBoot) returning = null;
                    boot = connectingBoot;
                    socket = s;
                }
                DataInputStream in = new DataInputStream(s.getInputStream());
                in.readFully(header);
                ByteBuffer h = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN);
                int magic = h.getInt(), rate = h.getInt(), channels = h.getInt(), bits = h.getInt();
                if (magic != FORMAT || bits != 16 || channels < 1 || channels > 2 || rate < 8000 || rate > 192000)
                    throw new IOException("unexpected format");
                int frame = channels * 2;
                int mask = channels == 1 ? AudioFormat.CHANNEL_OUT_MONO : AudioFormat.CHANNEL_OUT_STEREO;
                int minBytes = AudioTrack.getMinBufferSize(rate, mask, AudioFormat.ENCODING_PCM_16BIT);
                if (minBytes <= 0) throw new IOException("AudioTrack.getMinBufferSize: " + minBytes);
                int bufBytes = Math.max(minBytes, rate * BUFFER_MS / 1000 * frame);
                bufBytes += (frame - bufBytes % frame) % frame;
                AudioTrack.Builder builder = new AudioTrack.Builder()
                        .setAudioAttributes(new AudioAttributes.Builder()
                                .setUsage(AudioAttributes.USAGE_MEDIA)
                                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                        .setAudioFormat(new AudioFormat.Builder()
                                .setSampleRate(rate).setChannelMask(mask)
                                .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                        .setBufferSizeInBytes(bufBytes)
                        .setTransferMode(AudioTrack.MODE_STREAM);
                // Only a new track picks up the setting. Screen-off handoffs keep the live track.
                if (phoneSettings == null || !phoneSettings.getBoolean(AUDIO_EFFECTS, false))
                    builder.setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY);
                track = builder.build();
                synchronized (this) {
                    eofDraining = false;
                    output = track;
                    track.setVolume(focusVolume);
                }
                int bufFrames = Math.max(1, track.getBufferSizeInFrames());
                int target = Math.min(rate * TARGET_MS / 1000, Math.max(1, bufFrames / 2));
                // Start as soon as the cushion is queued. A short alert may never fill the
                // whole track, which is the default start threshold on streaming tracks.
                if (Build.VERSION.SDK_INT >= 31) track.setStartThresholdInFrames(target);
                int maxLagBytes = Math.max(bufBytes, rate * MAX_LAG_MS / 1000 * frame);
                int keepBytes = (target + rate * 15 / 1000) * frame;
                byte[] buf = new byte[Math.max(frame, rate / 100 * frame)];  // up to 10 ms per read
                byte[] cushion = new byte[target * frame];
                int carry = 0;
                float level = 0;
                long written = 0;
                long played = 0;
                int lastHead = 0;
                int playing = rate;
                boolean rateAdjustable = true;
                boolean trackActive = false;
                long drainDeadline = 0;
                int halLatencyMs = DEFAULT_HAL_MS;
                // The connected guest may differ from the one observed when
                // the panel opened.
                Burst discard = interrupted == null ? null : interrupted.forBoot(boot);
                boolean firstChunk = true;
                if (discard != null) s.setSoTimeout(IDLE_MS);
                while (running) {
                    if (observing != discard) {
                        if (observing != null) observing.readers.decrementAndGet();
                        observing = discard;
                        if (observing != null) observing.readers.incrementAndGet();
                    }
                    if (trackActive && carry == 0) {
                        int avail = in.available();
                        int head = track.getPlaybackHeadPosition();
                        int delta = head - lastHead;
                        if (delta > 0) {
                            played += delta;
                            lastHead = head;
                        }
                        long aheadFrames = written - played;
                        long totalLagBytes = Math.max(0L, aheadFrames) * frame + avail;
                        if (totalLagBytes > maxLagBytes && avail >= frame) {
                            long skip = Math.min(avail, totalLagBytes - keepBytes);
                            skip -= skip % frame;
                            while (skip > 0) {
                                int drop = (int) Math.min(skip, buf.length);
                                in.readFully(buf, 0, drop);
                                skip -= drop;
                            }
                        }
                    }
                    int n;
                    try {
                        // Finish a discarded partial frame before resuming.
                        int limit = discard != null && carry != 0 ? frame : buf.length;
                        n = in.read(buf, carry, limit - carry);
                    } catch (SocketTimeoutException e) {
                        n = 0;
                    }
                    if (returnLoss != null) {
                        interrupted = returnLoss;
                        returnLoss = null;
                        discard = interrupted.forBoot(boot);
                        if (discard != null) s.setSoTimeout(IDLE_MS);
                        if (trackActive) {
                            track.pause();
                            track.flush();
                            drainDeadline = 0;
                            trackActive = false;
                            latencyMs = 0;
                        }
                    }
                    // During reader overlap an old idle or mode result can
                    // still arrive. Check for a distinct call on this input
                    // before waiting. A settled discard needs no Binder poll.
                    if (n > 0 && interrupted != null && (discard == null
                            || discard.readers.get() > 1 || discard.checked.getCount() != 0
                            || discard.complete)) {
                        Burst previous = discard;
                        // Publish the new burst before getMode() can block. A
                        // replacement after stop() must inherit it even if the
                        // call ends while this reader is still in Binder.
                        synchronized (this) {
                            if (!running) break;
                            discard = new Burst(boot, true);
                            interrupted.pending = discard;
                        }
                        if (interrupted.audio.getMode() == AudioManager.MODE_NORMAL) {
                            discard.finishCheck(previous);
                            if (firstChunk && previous != null)
                                previous.checked.await(IDLE_MS, TimeUnit.MILLISECONDS);
                            if (carry == 0) {
                                discard = interrupted.forBoot(boot);
                                interrupted.pending = discard;
                                if (discard == null) interrupted = null;
                            } else {
                                // Complete the discarded partial frame before
                                // consulting the result on aligned input.
                                discard = previous;
                            }
                        } else {
                            discard.checked.countDown();
                            s.setSoTimeout(IDLE_MS);
                        }
                        firstChunk = false;
                    }
                    if (discard != null) {
                        if (n < 0) break;
                        // A socket timeout can split a frame. Keep counting
                        // discarded bytes until an idle, frame-aligned boundary.
                        carry = (carry + n) % frame;
                        if (n > 0 || carry != 0) continue;
                        discard.finishIdle();
                        discard = null;
                        // The old burst ended even if the call is still active.
                        // Check the mode again when the next bytes arrive.
                        interrupted.pending = null;
                        s.setSoTimeout(0);
                        continue;
                    }
                    // A clean speaker close can follow the final PCM write immediately.
                    // Drain on EOF too, before release discards the queued frames.
                    if (n <= 0) {
                        if (n < 0) synchronized (this) { eofDraining = true; }
                        if (trackActive && running) {
                            synchronized (this) { active = null; }  // already draining
                            // Older releases wait for a full buffer before starting. Finish
                            // priming short clips with silence so their first frames play.
                            if (Build.VERSION.SDK_INT < 31 && written < bufFrames) {
                                while (written < bufFrames) {
                                    int pad = (int) Math.min(target, bufFrames - written);
                                    writeFully(track, cushion, pad * frame);
                                    written += pad;
                                }
                            }
                            // Keep the track running until the tail has played. A new burst
                            // during this wait appends to the same stream. Bound the wait
                            // in case a route change stalls the playback head.
                            long now = android.os.SystemClock.uptimeMillis();
                            if (drainDeadline == 0) drainDeadline = now + MAX_SYNC_MS;
                            int delta = track.getPlaybackHeadPosition() - lastHead;
                            long remaining = written - played - Math.max(0, delta);
                            if (remaining > 0 && now < drainDeadline) {
                                int waitMs = (int) Math.min(IDLE_MS, (remaining * 1000 + rate - 1) / rate);
                                if (n < 0) {
                                    // EOF reads return immediately. Wait for the head instead.
                                    try {
                                        Thread.sleep(waitMs);
                                    } catch (InterruptedException stop) {
                                        return;
                                    }
                                } else {
                                    s.setSoTimeout(waitMs);
                                }
                                continue;
                            }
                            track.stop();
                            if (rateAdjustable && playing != rate) {
                                track.setPlaybackRate(rate);
                                playing = rate;
                            }
                            trackActive = false;
                            endBurst(true);
                            latencyMs = 0;
                            written = 0;
                            played = 0;
                            s.setSoTimeout(0);
                        }
                        if (n < 0) break;
                        continue;
                    }
                    if (drainDeadline != 0) {
                        drainDeadline = 0;
                        if (trackActive) s.setSoTimeout(IDLE_MS);
                    }
                    int total = carry + n;
                    int usable = total - (total % frame);
                    int rem = total - usable;
                    if (usable == 0) {
                        carry = rem;
                        continue;
                    }
                    boolean sound = audible(buf, usable);
                    if (!accept(track, sound)) break;
                    if (!trackActive) {
                        lastHead = track.getPlaybackHeadPosition();
                        written = 0;
                        played = 0;
                        // Prime <= half the track buffer before play() so start never blocks
                        // and AudioFlinger sees data on its first mixer cycle (zero startup underrun).
                        int cw = writeFully(track, cushion, cushion.length);
                        written += cw / frame;
                        latencyMs = clampSyncMs(halLatencyMs + target * 1000 / rate);
                        track.play();
                        trackActive = true;
                        int w = writeFully(track, buf, usable);
                        written += w / frame;
                        level = target;
                        latencyMs = clampSyncMs(halLatencyMs + (int) (written * 1000L / rate));
                        s.setSoTimeout(IDLE_MS);
                    } else {
                        int head = track.getPlaybackHeadPosition();
                        int delta = head - lastHead;
                        if (delta > 0) {
                            played += delta;
                            lastHead = head;
                        }
                        long ahead = written - played;
                        if (ahead <= 0) {
                            // Underrun after a host stall: re-prime a short jitter cushion.
                            int cw = writeFully(track, cushion, cushion.length);
                            written += cw / frame;
                            ahead = cw / frame;
                            level = target;
                        }
                        // Clock drift compensation when AudioTrack allows playback-rate adjustment.
                        // FastMixer tracks run at fixed native rate and reject setPlaybackRate().
                        if (rateAdjustable) {
                            level += (ahead - level) / 50f;
                            float off = Math.max(-1f, Math.min(1f, (level - target) / target));
                            int now = rate + Math.round(off * 10) * rate / 2000;
                            if (now != playing) {
                                if (track.setPlaybackRate(now) == AudioTrack.SUCCESS) {
                                    playing = now;
                                } else {
                                    rateAdjustable = false;
                                    playing = rate;
                                }
                            }
                        }
                        int w = writeFully(track, buf, usable);
                        written += w / frame;
                        long queuedFrames = Math.max(0L, written - played);
                        int queuedMs = (int) (queuedFrames * 1000L / rate);
                        int measured = measureLatencyMs(track, ts, written, rate, queuedMs);
                        if (measured >= 0) {
                            halLatencyMs = Math.max(0, Math.min(MAX_SYNC_MS, measured - queuedMs));
                            latencyMs = clampSyncMs(measured);
                        } else {
                            latencyMs = clampSyncMs(halLatencyMs + queuedMs);
                        }
                    }
                    synchronized (this) {
                        lastWrite = android.os.SystemClock.elapsedRealtime();
                        if (sound && returnLoss == null) {
                            active = track;
                            lastSound = lastWrite;
                        }
                    }
                    if (rem > 0) System.arraycopy(buf, usable, buf, 0, rem);
                    carry = rem;
                }
            } catch (InterruptedException e) {
                return;
            } catch (IOException | RuntimeException e) {
                failed = true;
                if (running) Log.d(TAG, "audio link reconnect", e);
            } finally {
                if (observing != null) observing.readers.decrementAndGet();
                endBurst(!failed);
                latencyMs = 0;
                synchronized (this) {
                    socket = null;
                    if (output == track) output = null;
                }
                if (track != null) track.release();
            }
            if (!running) return;
            try {
                Thread.sleep(500);
            } catch (InterruptedException e) {
                return;
            }
        }
    }

    private static int writeFully(AudioTrack track, byte[] samples, int length) throws IOException {
        int offset = 0;
        while (offset < length) {
            int n = track.write(samples, offset, length - offset);
            if (n <= 0) throw new IOException("AudioTrack write: " + n);
            offset += n;
        }
        return offset;
    }

    /**
     * Computes how long until the frame at `written` leaves the speaker, using AudioTrack's
     * presentation timestamp. Returns -1 when no valid timestamp is available yet.
     */
    private static int measureLatencyMs(AudioTrack track, AudioTimestamp ts, long written, int rate, int queuedMs) {
        if (!track.getTimestamp(ts)) return -1;
        if (ts.framePosition < 0 || ts.framePosition > written) return -1;
        long nowNs = System.nanoTime();
        long presentNs = ts.nanoTime + (written - ts.framePosition) * 1_000_000_000L / rate;
        long delayMs = (presentNs - nowNs) / 1_000_000L;
        if (delayMs < queuedMs - 20 || delayMs > MAX_SYNC_MS * 2L) return -1;
        return (int) Math.max(0L, delayMs);
    }

    private static int clampSyncMs(int ms) {
        return Math.max(0, Math.min(MAX_SYNC_MS, ms));
    }
}
