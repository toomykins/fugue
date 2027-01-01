package io.github.toomykins.fugue;

import android.content.res.Configuration;
import android.media.AudioManager;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;
import android.window.OnBackInvokedDispatcher;

import org.qtproject.qt.android.bindings.QtActivity;

/**
 * Fugue's Android activity: QtActivity plus custom theme, gamepad input interception and immersive
 * fullscreen application/reassertion.
 *
 * <p>The theme is set with {@link #setTheme(int)} <b>before</b> {@code super.onCreate()}: QtActivityBase's
 * onCreate otherwise calls {@code setTheme(Theme_DeviceDefault_DayNight)}, which replaces any manifest
 * theme with a light DayNight theme (white status/navigation bars in light mode). Setting FugueTheme here
 * makes Qt mark the theme custom and keep our transparent-bar/dark-window style.
 *
 * <p>Gamepad key/motion events are consumed here before Qt's input delegate sees them; mapped buttons are
 * reported to native Fugue code (app/androidgamepad.cpp) and everything else falls through unchanged.
 */
public class FugueActivity extends QtActivity {
    @Override
    public void onCreate(Bundle savedInstanceState) {
        setTheme(R.style.FugueTheme);
        super.onCreate(savedInstanceState);
        // The hardware volume keys control the media stream the game's audio plays on.
        setVolumeControlStream(AudioManager.STREAM_MUSIC);
        FugueGamepadInput.install(getApplicationContext());
        registerBackCallbackIfEnabled();
        FugueImeInsets.install(this);
        applyFullscreenNow();
        scheduleFullscreenReapply();
    }

    @Override
    public void onAttachedToWindow() {
        super.onAttachedToWindow();
        applyFullscreenNow();
        scheduleFullscreenReapply();
    }

    @Override
    protected void onResume() {
        super.onResume();
        FugueImeInsets.install(this);
        applyFullscreenNow();
        scheduleFullscreenReapply();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyFullscreenNow();
            scheduleFullscreenReapply();
        }
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        applyFullscreenNow();
        scheduleFullscreenReapply();
    }

    private boolean mBackConsumed;

    /**
     * Back / gesture-back. Native code decides (app/backdecision.h): it closes the topmost browser popup sheet, cancels an open
     * "Disconnect and quit?" confirmation, or, on the game screen, opens that confirmation instead of ending the session. Only
     * when it declines (the start dialog: nothing connected) does Back reach the default, which finishes the activity.
     *
     * <p>Which path delivers Back depends on predictive back. The manifest sets android:enableOnBackInvokedCallback="false" and
     * targetSdk is 34, and Android 16 enforces predictive back only for targetSdk 36+, so Back arrives as KEYCODE_BACK /
     * onBackPressed (gesture-back included) and this override is the handler. If a future build opts in (the application flag is
     * true), the OnBackInvokedCallback registered in {@link #registerBackCallbackIfEnabled} takes over and calls the same code.
     */
    @Override
    public void onBackPressed() {
        if (FugueGamepadInput.backPressed()) return;
        super.onBackPressed();  // nothing to close and no game up (the start dialog): the activity's default, which finishes it
    }

    /** The OnBackInvokedCallback's version of the above. It must not call super.onBackPressed(): with a callback registered the platform
     *  routes that back into the dispatcher, i.e. into this callback again. Unhandled Back finishes the activity here, explicitly. */
    private void handleBackFromCallback() {
        if (FugueGamepadInput.backPressed()) return;
        finish();
    }

    /** The API-33 types live here, so this class verifies and loads on API 28-32 devices (minSdk 28). */
    private static final class PredictiveBack {
        static void register(FugueActivity a) {
            a.getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, a::handleBackFromCallback);
        }
    }

    /** Predictive-back ready: registered only when the platform will actually deliver Back through it (API 33+ and opted in). */
    private void registerBackCallbackIfEnabled() {
        boolean enabled = false;
        try {
            enabled = Build.VERSION.SDK_INT >= 33 && getResources().getBoolean(R.bool.fugue_predictive_back);
        } catch (Throwable ignored) {
        }
        if (enabled) PredictiveBack.register(this);
        Log.i("Fugue", "back: path=" + (enabled ? "OnBackInvokedCallback (predictive back opted in)"
                : "legacy onBackPressed/KEYCODE_BACK (enableOnBackInvokedCallback=false, targetSdk 34)"));
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getKeyCode() == KeyEvent.KEYCODE_BACK) {
            if (event.getAction() == KeyEvent.ACTION_DOWN) {
                if (FugueGamepadInput.hasOpenPopup()) {
                    mBackConsumed = true;
                    return true;
                }
            } else if (event.getAction() == KeyEvent.ACTION_UP && mBackConsumed) {
                mBackConsumed = false;
                FugueGamepadInput.backPressed();
                return true;
            }
        }
        if (FugueGamepadInput.handleKeyEvent(event)) return true;
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (FugueGamepadInput.handleMotionEvent(event)) return true;
        return super.dispatchGenericMotionEvent(event);
    }

    private void applyFullscreenNow() {
        try {
            FugueAndroidFullscreen.applyToActivity(this);
        } catch (Throwable ignored) {
        }
    }

    /** Re-applies after the decor exists and after Qt's surface/window setup settles (300 ms delayed race guard). */
    private void scheduleFullscreenReapply() {
        Window window = getWindow();
        View decor = window != null ? window.getDecorView() : null;
        if (decor == null) return;
        decor.post(this::applyFullscreenNow);
        decor.postDelayed(this::applyFullscreenNow, 300);
    }
}
