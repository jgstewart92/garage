package org.jste.dbview;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.Typeface;
import java.nio.ByteBuffer;
import org.libsdl.app.SDLActivity;

/* The viewer (dbview) on SDL3. What SDL lacks here: glyphs, drawn from the
   bundled monospace font (Adwaita Mono) for view.c through android_glue.c. */
public class DbviewBase extends SDLActivity {
    private static Paint regular, bold;

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }

    private static Paint paint(String asset) {
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        try {
            p.setTypeface(Typeface.createFromAsset(mSingleton.getAssets(), asset));
        } catch (RuntimeException e) {
            p.setTypeface(Typeface.MONOSPACE);
        }
        p.setColor(0xffffffff);
        return p;
    }

    /* advance of one cell, ascent, line height, in pixels */
    public static int[] fontMetrics(int px) {
        if (regular == null) {
            regular = paint("AdwaitaMono-Regular.ttf");
            bold = paint("AdwaitaMono-Bold.ttf");
        }
        regular.setTextSize(px);
        bold.setTextSize(px);
        Paint.FontMetricsInt fm = regular.getFontMetricsInt();
        return new int[] { Math.round(regular.measureText("M")), -fm.ascent, fm.descent - fm.ascent };
    }

    /* w, h, left of the pen, top above the baseline, then w x h alpha values */
    public static int[] glyph(int cp, boolean wantBold) {
        Paint p = wantBold ? bold : regular;
        if (p == null) return new int[] { 0, 0, 0, 0 };
        String s = new String(Character.toChars(cp));
        Rect r = new Rect();
        p.getTextBounds(s, 0, s.length(), r);
        if (r.isEmpty()) return new int[] { 0, 0, 0, 0 };
        int w = r.width() + 2, h = r.height() + 2;
        Bitmap bm = Bitmap.createBitmap(w, h, Bitmap.Config.ALPHA_8);
        new Canvas(bm).drawText(s, 1 - r.left, 1 - r.top, p);
        int stride = bm.getRowBytes();
        byte[] a = new byte[stride * h];
        bm.copyPixelsToBuffer(ByteBuffer.wrap(a));
        bm.recycle();
        int[] out = new int[4 + w * h];
        out[0] = w; out[1] = h; out[2] = r.left - 1; out[3] = 1 - r.top;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) out[4 + y * w + x] = a[y * stride + x] & 0xff;
        return out;
    }
}
