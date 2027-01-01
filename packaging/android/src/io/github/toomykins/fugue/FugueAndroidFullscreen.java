package io.github.toomykins.fugue;

import android.app.Activity;
import android.graphics.Color;
import android.os.Build;
import android.os.Looper;
import android.util.Log;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * Android immersive-sticky fullscreen for Fugue's QtActivity.
 *
 * <p>Uses AndroidX WindowCompat (present in the Qt Android Gradle template as androidx.core:core:1.17.0)
 * for edge-to-edge + insets hiding on API 28+:
 * <ul>
 *   <li>{@code WindowCompat.setDecorFitsSystemWindows(window, false)} (layout flags on API 28-29,
 *       framework setDecorFitsSystemWindows on API 30+; called on every API including Android 16, since
 *       skipping it there left decorFits true and kept the window inside the decorated area).</li>
 *   <li>Transparent status/navigation bar colors and contrast scrims off, light bar appearances off
 *       (light icons over the game), black decor background so no white band peeks through.</li>
 *   <li>{@code WindowInsetsControllerCompat} + framework {@code WindowInsetsController}: hide systemBars
 *       (status + navigation), {@code BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE}, clear LIGHT_STATUS/NAVIGATION
 *       appearance bits.</li>
 *   <li>API 28-29 keeps the legacy immersive-sticky systemUiVisibility + FLAG_FULLSCREEN fallback.</li>
 * </ul>
 *
 * <p>Called from FugueActivity.onCreate (after setTheme before super), onAttachedToWindow, onResume,
 * onWindowFocusChanged, onConfigurationChanged and its posted/delayed reapply runnables, and via JNI from
 * the Qt GUI thread after window show; all window work runs on the Android UI thread.
 */
public final class FugueAndroidFullscreen {
    private static final String TAG = "FugueFullscreen";
    private static final int LIGHT_BARS = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
            | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;

    private FugueAndroidFullscreen() {}

    /** Applies immersive sticky fullscreen and returns a specific mechanism token for diagnostics. */
    public static String applyFullscreen() {
        final Activity activity = FugueAndroidMetrics.findQtActivity();
        if (activity == null) return "no-activity";
        if (Looper.myLooper() == Looper.getMainLooper()) {
            try {
                return applyToActivity(activity);
            } catch (Throwable t) {
                return "error:" + t.getClass().getSimpleName();
            }
        }
        final String[] out = new String[1];
        final CountDownLatch done = new CountDownLatch(1);
        activity.runOnUiThread(() -> {
            try {
                out[0] = applyToActivity(activity);
            } catch (Throwable t) {
                out[0] = "error:" + t.getClass().getSimpleName();
            } finally {
                done.countDown();
            }
        });
        try {
            if (!done.await(2, TimeUnit.SECONDS)) return "timeout";
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return "interrupted";
        }
        return out[0] == null ? "empty" : out[0];
    }

    /** Applies fullscreen to a specific activity; also called by FugueActivity lifecycle hooks. */
    static String applyToActivity(Activity activity) {
        if (activity == null) return "no-activity";
        Window window = activity.getWindow();
        if (window == null) return "no-window";
        View decor = window.getDecorView();
        if (decor == null) return "no-decor";

        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        boolean edgeToEdge = false;
        try {
            WindowCompat.setDecorFitsSystemWindows(window, false);
            edgeToEdge = true;
        } catch (Throwable t) {
            if (Build.VERSION.SDK_INT >= 30) {
                try {
                    window.setDecorFitsSystemWindows(false);
                    edgeToEdge = true;
                } catch (Throwable ignored) {
                }
            }
        }

        // Transparent bars and no contrast scrims, even when transient bars are swiped in. Call the
        // deprecated color setters too: they are harmless no-ops on Android 15+ and cover API 28-34.
        try {
            window.setStatusBarColor(Color.TRANSPARENT);
        } catch (Throwable ignored) {
        }
        try {
            window.setNavigationBarColor(Color.TRANSPARENT);
        } catch (Throwable ignored) {
        }
        if (Build.VERSION.SDK_INT >= 29) {
            try {
                window.setStatusBarContrastEnforced(false);
                window.setNavigationBarContrastEnforced(false);
            } catch (Throwable ignored) {
            }
        }
        try {
            decor.setBackgroundColor(Color.BLACK);
        } catch (Throwable ignored) {
        }
        applyCutoutShortEdges(window);

        String path;
        if (Build.VERSION.SDK_INT >= 30) {
            String frameworkPath = null;
            try {
                WindowInsetsController controller = window.getInsetsController();
                if (controller != null) {
                    controller.setSystemBarsBehavior(
                            WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                    controller.setSystemBarsAppearance(0, LIGHT_BARS);
                    controller.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                    frameworkPath = "windowinsetscontroller-api" + Build.VERSION.SDK_INT;
                }
            } catch (Throwable ignored) {
            }
            // Compat controller mirrors the same request and covers any framework-controller edge case.
            try {
                WindowInsetsControllerCompat compat = WindowCompat.getInsetsController(window, decor);
                if (compat != null) {
                    compat.setAppearanceLightStatusBars(false);
                    compat.setAppearanceLightNavigationBars(false);
                    compat.setSystemBarsBehavior(
                            WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                    compat.hide(WindowInsetsCompat.Type.systemBars());
                }
            } catch (Throwable ignored) {
            }
            if (frameworkPath != null) {
                path = frameworkPath + "-edgeToEdge-decorFits" + (edgeToEdge ? "0" : "?")
                        + "-compat" + Build.VERSION.SDK_INT;
            } else {
                applyLegacyFlags(window, decor);
                path = "legacy-flags-fallback-api" + Build.VERSION.SDK_INT
                        + "-edgeToEdge-decorFits" + (edgeToEdge ? "0" : "?");
            }
        } else {
            try {
                WindowInsetsControllerCompat compat = WindowCompat.getInsetsController(window, decor);
                if (compat != null) {
                    compat.setAppearanceLightStatusBars(false);
                    compat.setAppearanceLightNavigationBars(false);
                    compat.setSystemBarsBehavior(
                            WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                    compat.hide(WindowInsetsCompat.Type.systemBars());
                }
            } catch (Throwable ignored) {
            }
            applyLegacyFlags(window, decor);
            path = "legacy-immersive-sticky-api" + Build.VERSION.SDK_INT
                    + "-edgeToEdge-decorFits" + (edgeToEdge ? "0" : "?");
        }

        try {
            decor.requestApplyInsets();
            decor.post(decor::requestApplyInsets);
        } catch (Throwable ignored) {
        }
        Log.i(TAG, "applied path=" + path);
        return path;
    }

    private static void applyLegacyFlags(Window window, View decor) {
        int flags = View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION;
        decor.setSystemUiVisibility(flags);
        window.addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
    }

    private static void applyCutoutShortEdges(Window window) {
        if (Build.VERSION.SDK_INT < 28) return;
        try {
            WindowManager.LayoutParams attrs = window.getAttributes();
            // SHORT_EDGES everywhere: Qt's showFullScreen sets exactly this on every show/raise/state change, so any other
            // value here would be rewritten and force a relayout each time. A landscape cutout on the left/right is a short edge.
            attrs.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            window.setAttributes(attrs);
        } catch (Throwable ignored) {
        }
    }
}
