package io.github.toomykins.fugue;

import android.app.Activity;
import android.graphics.Rect;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.View;
import android.view.ViewTreeObserver;

import androidx.core.view.ViewCompat;
import androidx.core.view.WindowInsetsCompat;

/**
 * Soft-keyboard height for native code, independent of Qt's own keyboard signal. The window is fullscreen/edge to edge and
 * the soft input mode is adjustNothing, so nothing resizes it; the C++ side lays the skin client out above the keyboard
 * (app/androidscale.cpp androidWatchIme, shell/imeinset.h). Qt only learns about keyboards it opened itself, so a text
 * field inside a native WebView needs this signal.
 *
 * <p>Sources (reported in native pixels, source 0 or 1):
 * <ul>
 *   <li>API 30+ (source 0 "insets"): a decor-view OnApplyWindowInsets listener reading {@code WindowInsetsCompat.Type.ime()}
 *       (it passes the insets on unchanged).</li>
 *   <li>API 28-29 (source 1 "layout"): the classic visible-display-frame comparison from a global-layout listener, plus
 *       {@link #probe()} which native code calls when Qt's own visibility flips.</li>
 * </ul>
 */
public final class FugueImeInsets {
    private static final String TAG = "FugueIme";
    private static final Handler HANDLER = new Handler(Looper.getMainLooper());
    private static View sDecor;
    private static int sPx;
    private static boolean sVisible;
    private static int sSource = -1;
    private static boolean sNativeReady;

    private FugueImeInsets() {}

    /** Idempotent; call on the UI thread once the decor view exists. */
    public static void install(Activity activity) {
        try {
            if (activity == null || activity.getWindow() == null) return;
            final View decor = activity.getWindow().getDecorView();
            if (decor == null || decor == sDecor) return;
            sDecor = decor;
            if (Build.VERSION.SDK_INT >= 30) {
                ViewCompat.setOnApplyWindowInsetsListener(decor, (v, insets) -> {
                    boolean visible = insets.isVisible(WindowInsetsCompat.Type.ime());
                    int bottom = insets.getInsets(WindowInsetsCompat.Type.ime()).bottom;
                    report(visible ? bottom : 0, visible, 0);
                    return ViewCompat.onApplyWindowInsets(v, insets);  // unchanged for everyone else
                });
                decor.requestApplyInsets();
            } else {
                decor.getViewTreeObserver().addOnGlobalLayoutListener(new ViewTreeObserver.OnGlobalLayoutListener() {
                    @Override
                    public void onGlobalLayout() {
                        probeLayout(decor);
                    }
                });
            }
            Log.i(TAG, "installed api=" + Build.VERSION.SDK_INT + " source=" + (Build.VERSION.SDK_INT >= 30 ? "insets" : "layout"));
        } catch (Throwable t) {
            Log.e(TAG, "install failed", t);
        }
    }

    /** Called from native when Qt's own keyboard visibility changes (and shortly after, to catch the animation end). */
    public static void probe() {
        HANDLER.post(FugueImeInsets::probeNow);
        HANDLER.postDelayed(FugueImeInsets::probeNow, 200);
    }

    private static void probeNow() {
        final View decor = sDecor;
        if (decor == null) return;
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                androidx.core.view.WindowInsetsCompat root = ViewCompat.getRootWindowInsets(decor);
                if (root != null) {
                    boolean visible = root.isVisible(WindowInsetsCompat.Type.ime());
                    int bottom = root.getInsets(WindowInsetsCompat.Type.ime()).bottom;
                    report(visible ? bottom : 0, visible, 0);
                }
            } catch (Throwable ignored) {
            }
        } else {
            probeLayout(decor);
        }
    }

    private static void probeLayout(View decor) {
        try {
            Rect r = new Rect();
            decor.getWindowVisibleDisplayFrame(r);
            int full = decor.getRootView().getHeight();
            int kb = full - r.bottom;
            boolean visible = kb > full * 0.15;
            report(visible ? kb : 0, visible, 1);
        } catch (Throwable ignored) {
        }
    }

    private static synchronized void report(int px, boolean visible, int source) {
        sPx = px;
        sVisible = visible;
        sSource = source;
        send();
    }

    /** Native calls this right after it registers {@link #nativeImeInset}, to deliver anything reported before. */
    public static synchronized void flushPending() {
        sNativeReady = true;
        if (sSource >= 0) send();
    }

    private static void send() {
        if (!sNativeReady) return;
        try {
            nativeImeInset(sPx, sVisible, sSource);
        } catch (Throwable t) {
            sNativeReady = false;
        }
    }

    private static native void nativeImeInset(int px, boolean visible, int source);
}