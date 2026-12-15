// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.SystemClock;

import java.io.File;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;

final class BootLogConsole {
    private static final int MAX_LINES = 160;
    private static final int MAX_READ_BYTES = 64 * 1024;

    private static final int COLOR_BG = 0xFF000000;
    private static final int COLOR_HEADER = 0xFF4ADE80;
    private static final int COLOR_SUBHEADER = 0xFFA1A1AA;
    private static final int COLOR_DIVIDER = 0xFF27272A;
    private static final int COLOR_OK = 0xFF4ADE80;
    private static final int COLOR_ERR = 0xFFFF6B6B;
    private static final int COLOR_WARN = 0xFFFFD166;
    private static final int COLOR_DIM = 0xFF71717A;
    private static final int COLOR_TEXT = 0xFFE4E4E7;

    private static final class Entry {
        String text;
        int color;
        int repeats;
        String rawKey;

        Entry(String text, int color, String rawKey) {
            this.text = text;
            this.color = color;
            this.repeats = 1;
            this.rawKey = rawKey;
        }
    }

    private static final class Tailer {
        final String tag;
        final String filename;
        long offset;
        long lineCount;
        String partial = "";

        Tailer(String tag, String filename) {
            this.tag = tag;
            this.filename = filename;
        }
    }

    private final Context app;
    private final Tailer kern = new Tailer("kern", "ikernel.log");
    private final Tailer gpu = new Tailer("gpu ", "gpu-host.log");
    private final Tailer prep = new Tailer("prep", "fwprep.log");
    private final ArrayDeque<Entry> lines = new ArrayDeque<>(MAX_LINES);
    private final Paint headerPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint linePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint dividerPaint = new Paint();

    private long startedAtMs = SystemClock.uptimeMillis();
    private long lastPollMs;
    private File lastHome;

    BootLogConsole(Context context) {
        this.app = context.getApplicationContext();
        headerPaint.setTypeface(Typeface.MONOSPACE);
        headerPaint.setFakeBoldText(true);
        linePaint.setTypeface(Typeface.MONOSPACE);
        dividerPaint.setColor(COLOR_DIVIDER);
        dividerPaint.setStrokeWidth(2f);
    }

    synchronized void poll() {
        long now = SystemClock.uptimeMillis();
        if (now - lastPollMs < 180) return;
        lastPollMs = now;
        File home = Kernel.home(app);
        if (lastHome == null || !lastHome.equals(home)) {
            lastHome = home;
            resetLocked(now);
        }
        pollFileLocked(home, prep, now);
        pollFileLocked(home, kern, now);
        pollFileLocked(home, gpu, now);
    }

    private void resetLocked(long now) {
        startedAtMs = now;
        kern.offset = gpu.offset = prep.offset = 0;
        kern.lineCount = gpu.lineCount = prep.lineCount = 0;
        kern.partial = gpu.partial = prep.partial = "";
        lines.clear();
        pushLineLocked("sys ", "iDroid v0.9-v22 live boot console ready", COLOR_OK, now);
    }

    private void pollFileLocked(File home, Tailer t, long now) {
        File f = new File(home, t.filename);
        if (!f.exists()) return;
        long len = f.length();
        if (len < t.offset) {

            t.offset = 0;
            t.partial = "";
            t.lineCount = 0;
            if (t == kern) {
                startedAtMs = now;
                lines.clear();
                pushLineLocked("sys ", "--- new boot session ---", COLOR_OK, now);
            }
        }
        if (len == t.offset) return;

        if (t.offset == 0 && len > MAX_READ_BYTES) {
            t.offset = len - MAX_READ_BYTES;
        }
        long toRead = Math.min(len - t.offset, MAX_READ_BYTES);
        byte[] buf = new byte[(int) toRead];
        int got;
        try (RandomAccessFile raf = new RandomAccessFile(f, "r")) {
            raf.seek(t.offset);
            got = raf.read(buf);
        } catch (Exception ignored) {
            return;
        }
        if (got <= 0) return;
        t.offset += got;
        String chunk = t.partial + new String(buf, 0, got, StandardCharsets.UTF_8);
        int start = 0;
        for (int i = 0; i < chunk.length(); i++) {
            if (chunk.charAt(i) == '\n') {
                String raw = chunk.substring(start, i);
                if (raw.endsWith("\r")) raw = raw.substring(0, raw.length() - 1);
                start = i + 1;
                acceptLineLocked(t, raw, now);
            }
        }
        t.partial = chunk.substring(start);
        if (t.partial.length() > 4096) t.partial = "";
    }

    private void acceptLineLocked(Tailer t, String raw, long now) {
        if (raw.isEmpty()) return;

        if (t == kern) {
            if (raw.startsWith("  kev ") || raw.startsWith("  kq ") || raw.startsWith("    knote ")) return;
            if (raw.startsWith("  x0  ") || raw.startsWith("  x4  ") || raw.startsWith("  x8  ")
                    || raw.startsWith("  x12 ") || raw.startsWith("  x16 ") || raw.startsWith("  x20 ")
                    || raw.startsWith("  x24 ") || raw.startsWith("  x28 ")) return;
            if (raw.startsWith("  frame  ")) return;
        }
        t.lineCount++;
        String trimmed = raw.trim();
        if (trimmed.isEmpty()) return;
        int color = classifyColor(trimmed);
        pushLineLocked(t.tag, trimmed, color, now);
    }

    private void pushLineLocked(String tag, String msg, int color, long now) {
        String key = tag + "|" + msg;
        Entry last = lines.peekLast();
        if (last != null && last.rawKey.equals(key)) {
            last.repeats++;
            return;
        }
        double sec = Math.max(0.0, (now - startedAtMs) / 1000.0);
        String formatted = String.format("[%6.1f] [%s] %s", sec, tag, msg);
        if (lines.size() >= MAX_LINES) lines.pollFirst();
        lines.addLast(new Entry(formatted, color, key));
    }

    private static int classifyColor(String s) {
        String lo = s.toLowerCase();
        if (lo.contains("fatal") || lo.contains("abort") || lo.contains("signal 11")
                || lo.contains("signal 31") || lo.contains("signal 6") || lo.contains("fault")
                || lo.contains("refused") || lo.contains("failed") || lo.contains("denied")
                || lo.contains("error")) {
            return COLOR_ERR;
        }
        if (lo.contains("exits, status") || lo.contains("mobileactivationd") || lo.contains("breakpoint") || lo.contains("warn")
                || lo.contains("degrade") || lo.contains("precision note")) {
            return COLOR_WARN;
        }
        if (lo.contains("ikernel: start") || lo.contains("listening") || lo.contains("applied") || lo.contains("opened")
                || lo.contains("device made") || lo.contains("shaderint64") || lo.contains("the gpu:")
                || lo.contains("speaker:") || lo.contains("wifi:") || lo.contains("battery:")
                || lo.contains("torch:") || lo.contains("surface ") || lo.contains("ok")) {
            return COLOR_OK;
        }
        if (lo.startsWith("gpu-host: calls:") || lo.startsWith("gpu-host: delivery")) {
            return COLOR_DIM;
        }
        return COLOR_TEXT;
    }

    synchronized void draw(Canvas c, RectF screen, String status, String statusDetail,
                           boolean connected, boolean ready, long frames, float opacity) {
        poll();
        int saved = opacity < 1f ? c.saveLayerAlpha(screen, (int) (255 * opacity)) : c.save();
        c.drawColor(COLOR_BG);

        float w = screen.width();
        float h = screen.height();
        float padX = Math.max(18f, w * 0.03f);
        float topY = screen.top + Math.max(88f, h * 0.055f);
        float bottomY = screen.bottom - Math.max(40f, h * 0.03f);

        float headerSize = Math.max(22f, Math.min(34f, w * 0.028f));
        float textSize = Math.max(19f, Math.min(28f, w * 0.023f));
        float lineHeight = textSize * 1.32f;

        long now = SystemClock.uptimeMillis();
        double elapsed = Math.max(0.0, (now - startedAtMs) / 1000.0);

        headerPaint.setTextSize(headerSize);
        headerPaint.setColor(COLOR_HEADER);
        String hdr = String.format("iDroid v0.9-v22 [%.1fs] k:%d g:%d f:%d %s",
                elapsed, kern.lineCount, gpu.lineCount, frames,
                ready ? "READY" : (connected ? "UP" : "WAIT"));
        c.drawText(hdr, screen.left + padX, topY, headerPaint);

        linePaint.setTextSize(textSize);
        linePaint.setColor(COLOR_SUBHEADER);
        String sub = (status != null && !status.isEmpty()) ? status : "Booting iOS...";
        if (statusDetail != null && !statusDetail.isEmpty()) {
            sub = sub + " — " + statusDetail;
        }
        float maxW = w - padX * 2f;
        c.drawText(clipLine(sub, linePaint, maxW), screen.left + padX, topY + lineHeight, linePaint);

        float divY = topY + lineHeight * 1.55f;
        c.drawLine(screen.left + padX, divY, screen.right - padX, divY, dividerPaint);

        float consoleTop = divY + lineHeight * 1.1f;
        int maxRows = Math.max(1, (int) ((bottomY - consoleTop) / lineHeight));
        List<String> rows = new ArrayList<>(maxRows + 8);
        List<Integer> rowColors = new ArrayList<>(maxRows + 8);

        for (Entry e : lines) {
            String full = e.repeats > 1 ? (e.text + "  (x" + e.repeats + ")") : e.text;
            wrapInto(full, e.color, linePaint, maxW, rows, rowColors);
        }
        if (rows.isEmpty()) {
            rows.add(String.format("[%6.1f] [sys ] Waiting for ikernel.log / gpu-host.log...", elapsed));
            rowColors.add(COLOR_DIM);
        }

        boolean blink = ((now / 500) & 1) == 0;
        if (blink && !rows.isEmpty()) {
            int lastIdx = rows.size() - 1;
            rows.set(lastIdx, rows.get(lastIdx) + " _");
        }

        int firstRow = Math.max(0, rows.size() - maxRows);
        float y = consoleTop;
        for (int i = firstRow; i < rows.size(); i++) {
            linePaint.setColor(rowColors.get(i));
            c.drawText(rows.get(i), screen.left + padX, y, linePaint);
            y += lineHeight;
        }

        c.restoreToCount(saved);
    }

    private static String clipLine(String s, Paint p, float maxW) {
        int fit = p.breakText(s, true, maxW, null);
        if (fit >= s.length()) return s;
        return fit > 3 ? s.substring(0, fit - 3) + "..." : s.substring(0, fit);
    }

    private static void wrapInto(String s, int color, Paint p, float maxW,
                                 List<String> outRows, List<Integer> outColors) {
        int pos = 0;
        int len = s.length();
        int wrapped = 0;
        while (pos < len && wrapped < 3) {
            int count = p.breakText(s, pos, len, true, maxW, null);
            if (count <= 0) break;
            String part = s.substring(pos, pos + count);
            if (wrapped > 0) part = "    " + part;
            outRows.add(part);
            outColors.add(color);
            pos += count;
            wrapped++;
        }
    }
}
