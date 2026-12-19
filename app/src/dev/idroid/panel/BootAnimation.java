// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;

/** Maple Next's launcher mark, drawn in the same coordinates as the icon. */
final class BootAnimation {
    static final float INTRO = 4.3f;
    static final float WIDTH = 52, TOP = -21, BOTTOM = 21;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path left = new Path(), right = new Path();

    BootAnimation() {
        left.moveTo(-26, 21);
        left.lineTo(-26, -21);
        left.lineTo(-17, -21);
        left.lineTo(0, 0);
        left.lineTo(-7, 9);
        left.lineTo(-16, -2);
        left.lineTo(-16, 21);
        left.close();
        right.moveTo(-7, 9);
        right.lineTo(17, -21);
        right.lineTo(26, -21);
        right.lineTo(26, 21);
        right.lineTo(16, 21);
        right.lineTo(16, -2);
        right.lineTo(0, 18);
        right.close();
    }

    void draw(Canvas c, float cx, float cy, float unit, float t) {
        int alpha = Math.round(255 * Math.min(1f, Math.max(0f, t / 0.4f)));
        c.save();
        c.translate(cx, cy);
        c.scale(unit, unit);
        fill.setColor(0xFFFF714D);
        fill.setAlpha(alpha);
        c.drawPath(left, fill);
        fill.setColor(0xFFFFC071);
        fill.setAlpha(alpha);
        c.drawPath(right, fill);
        c.restore();
    }
}
