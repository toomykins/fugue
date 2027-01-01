package io.github.toomykins.fugue;

import android.app.Activity;
import android.content.Context;
import android.view.DisplayCutout;
import android.graphics.Insets;
import android.graphics.Rect;
import android.os.Build;
import android.os.Looper;
import android.util.DisplayMetrics;
import android.util.TypedValue;
import android.view.Display;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.WindowMetrics;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * Android-only startup metrics for Fugue's native-density fullscreen layout, called before QApplication from native code.
 *
 * In fullscreen the status/navigation bars are hidden and the game fits the full display minus the display cutout only.
 * Returns:
 *   usableW,usableH,fullW,fullH,density,cutL,cutT,cutR,cutB,contentW,contentH,path,sysL,sysT,sysR,sysB
 * (physical pixels; density as float). API 30+ uses WindowManager WindowMetrics + WindowInsets: usable = bounds minus
 * displayCutout insets only (system bar insets are logged separately and not subtracted). API 28-29 uses DisplayMetrics
 * full display minus DisplayCutout safe insets from the decor root window insets when available. The Activity is found
 * through Qt's own QtNative.activity() (reflection, app class, allowed) with ActivityThread/Application fallbacks.
 */
public final class FugueAndroidMetrics {
    private FugueAndroidMetrics() {}

    public static String usableMetrics() {
        final Activity activity = findQtActivity();
        if (activity != null) {
            if (Looper.myLooper() == Looper.getMainLooper()) {
                try {
                    return compute(activity);
                } catch (Throwable ignored) {
                    return "";
                }
            }
            final String[] out = new String[1];
            final CountDownLatch done = new CountDownLatch(1);
            activity.runOnUiThread(() -> {
                try {
                    out[0] = compute(activity);
                } catch (Throwable ignored) {
                    out[0] = null;
                } finally {
                    done.countDown();
                }
            });
            try {
                if (!done.await(2, TimeUnit.SECONDS)) return "";
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return "";
            }
            return out[0] == null ? "" : out[0];
        }
        Context ctx = null;
        try {
            Class<?> at = Class.forName("android.app.ActivityThread");
            Method current = at.getMethod("currentApplication");
            Object app = current.invoke(null);
            if (app instanceof Context) ctx = (Context) app;
        } catch (Throwable ignored) {
        }
        if (ctx == null) return "";
        try {
            return compute(ctx);
        } catch (Throwable ignored) {
            return "";
        }
    }

    /** Package-private so FugueAndroidFullscreen uses the same QtActivity lookup. */
    static Activity findQtActivity() {
        try {
            Class<?> qtNative = Class.forName("org.qtproject.qt.android.QtNative");
            Method activity = qtNative.getDeclaredMethod("activity");
            activity.setAccessible(true);
            Object a = activity.invoke(null);
            if (a instanceof Activity && !((Activity) a).isFinishing()) return (Activity) a;
        } catch (Throwable ignored) {
        }
        // Some Qt versions keep QtNative package-private fields differently; try ActivityThread's records as a fallback.
        try {
            Class<?> at = Class.forName("android.app.ActivityThread");
            Method current = at.getMethod("currentActivityThread");
            Object thread = current.invoke(null);
            if (thread != null) {
                Field activities = at.getDeclaredField("mActivities");
                activities.setAccessible(true);
                Object value = activities.get(thread);
                if (value instanceof Map) {
                    for (Object record : ((Map<?, ?>) value).values()) {
                        if (record == null) continue;
                        Field f = record.getClass().getDeclaredField("activity");
                        f.setAccessible(true);
                        Object a = f.get(record);
                        if (a instanceof Activity && !((Activity) a).isFinishing()) return (Activity) a;
                    }
                }
            }
        } catch (Throwable ignored) {
        }
        return null;
    }

    private static String compute(Context ctx) {
        DisplayMetrics dm = ctx.getResources().getDisplayMetrics();
        boolean realMetrics = false;
        if (Build.VERSION.SDK_INT < 30) {
            // API 28-29 has no WindowMetrics; resources' DisplayMetrics can be the system-bar-reserved app area.
            // getRealMetrics reports the full physical display, matching the fullscreen (bars hidden) layout.
            try {
                WindowManager wm = (WindowManager) ctx.getSystemService(Context.WINDOW_SERVICE);
                Display display = wm != null ? wm.getDefaultDisplay() : null;
                if (display != null) {
                    DisplayMetrics real = new DisplayMetrics();
                    display.getRealMetrics(real);
                    if (real.widthPixels > 0 && real.heightPixels > 0) {
                        dm = real;
                        realMetrics = true;
                    }
                }
            } catch (Throwable ignored) {
            }
        }
        double density = dm.density > 0.0f ? (double) dm.density : Math.max(1.0, dm.densityDpi / 160.0);
        int fullW = dm.widthPixels > 0 ? dm.widthPixels : 0;
        int fullH = dm.heightPixels > 0 ? dm.heightPixels : 0;
        int usableW = fullW;
        int usableH = fullH;
        int cutL = 0, cutT = 0, cutR = 0, cutB = 0;
        int sysL = 0, sysT = 0, sysR = 0, sysB = 0;
        int contentW = 0, contentH = 0;
        String path = realMetrics ? "realmetrics" : "displaymetrics";

        if (Build.VERSION.SDK_INT >= 30) {
            try {
                WindowManager wm = (WindowManager) ctx.getSystemService(Context.WINDOW_SERVICE);
                if (wm != null) {
                    WindowMetrics metrics = null;
                    try {
                        if (ctx instanceof Activity) metrics = wm.getCurrentWindowMetrics();
                    } catch (Throwable ignored) {
                    }
                    if (metrics == null) {
                        try {
                            metrics = wm.getMaximumWindowMetrics();
                            path = "windowmetrics-maximum";
                        } catch (Throwable ignored) {
                        }
                    } else {
                        path = "windowmetrics-current";
                    }
                    if (metrics != null) {
                        Rect bounds = metrics.getBounds();
                        WindowInsets wi = metrics.getWindowInsets();
                        if (bounds.width() > 0 && bounds.height() > 0) {
                            if (wi != null) {
                                Insets cut = wi.getInsets(WindowInsets.Type.displayCutout());
                                Insets sys = wi.getInsets(WindowInsets.Type.systemBars());
                                cutL = cut.left;
                                cutT = cut.top;
                                cutR = cut.right;
                                cutB = cut.bottom;
                                sysL = sys.left;
                                sysT = sys.top;
                                sysR = sys.right;
                                sysB = sys.bottom;
                            }
                            int uw = bounds.width() - cutL - cutR;
                            int uh = bounds.height() - cutT - cutB;
                            if (uw > 0 && uh > 0) {
                                usableW = uw;
                                usableH = uh;
                            }
                        }
                    }
                }
            } catch (Throwable ignored) {
            }
        } else if (ctx instanceof Activity) {
            // API 28-29: fullscreen hides system bars; reserve only the display cutout safe insets when present.
            try {
                Activity activity = (Activity) ctx;
                Window window = activity.getWindow();
                View decor = window != null ? window.getDecorView() : null;
                WindowInsets wi = decor != null ? decor.getRootWindowInsets() : null;
                DisplayCutout cut = wi != null ? wi.getDisplayCutout() : null;
                if (cut != null) {
                    cutL = cut.getSafeInsetLeft();
                    cutT = cut.getSafeInsetTop();
                    cutR = cut.getSafeInsetRight();
                    cutB = cut.getSafeInsetBottom();
                    int uw = fullW - cutL - cutR;
                    int uh = fullH - cutT - cutB;
                    if (uw > 0 && uh > 0) {
                        usableW = uw;
                        usableH = uh;
                        path = realMetrics ? "legacy-realmetrics-cutout" : "legacy-cutout";
                    }
                }
            } catch (Throwable ignored) {
            }
        }

        if (ctx instanceof Activity) {
            try {
                Activity activity = (Activity) ctx;
                // Log the laid-out content view size for diagnostics only: fullscreen metrics must not shrink back to a
                // pre-fullscreen content size.
                View content = activity.findViewById(android.R.id.content);
                if (content != null) {
                    contentW = content.getWidth();
                    contentH = content.getHeight();
                }
                if (!path.contains("+actionbar")) {
                    try {
                        boolean hasActionBar = false;
                        android.app.ActionBar ab = activity.getActionBar();
                        if (ab != null) {
                            hasActionBar = true;
                        } else {
                            TypedValue want = new TypedValue();
                            TypedValue noTitle = new TypedValue();
                            boolean actionBarAttr = activity.getTheme().resolveAttribute(
                                    android.R.attr.windowActionBar, want, true) && want.data != 0;
                            boolean noTitleAttr = activity.getTheme().resolveAttribute(
                                    android.R.attr.windowNoTitle, noTitle, true) && noTitle.data != 0;
                            hasActionBar = actionBarAttr && !noTitleAttr;
                        }
                        if (hasActionBar) {
                            TypedValue tv = new TypedValue();
                            if (activity.getTheme().resolveAttribute(android.R.attr.actionBarSize, tv, true)) {
                                int bar = TypedValue.complexToDimensionPixelSize(tv.data, dm);
                                if (bar > 0 && bar < usableH) {
                                    usableH -= bar;
                                    path = path + "+actionbar";
                                }
                            }
                        }
                    } catch (Throwable ignored) {
                    }
                }
            } catch (Throwable ignored) {
            }
        }

        return String.format(Locale.US, "%d,%d,%d,%d,%.4f,%d,%d,%d,%d,%d,%d,%s,%d,%d,%d,%d",
                usableW, usableH, fullW, fullH, density, cutL, cutT, cutR, cutB,
                contentW, contentH, path, sysL, sysT, sysR, sysB);
    }
}
