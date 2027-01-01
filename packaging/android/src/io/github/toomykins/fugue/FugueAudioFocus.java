package io.github.toomykins.fugue;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;

/**
 * Audio focus for Fugue's native AAudio output (audio/androidsink.cpp). The native sink asks for focus when output
 * starts or resumes and gives it up when it pauses for the background or closes. Only a transient loss (phone call,
 * alarm) is reported to native code, which pauses output until the gain; a permanent loss or a duck request is left to
 * the system, which ducks a game stream by itself.
 */
public final class FugueAudioFocus {
    private static AudioFocusRequest sRequest;  // the single request (and listener), reused for every request/abandon
    private static AudioManager sManager;

    private FugueAudioFocus() {}

    private static final AudioManager.OnAudioFocusChangeListener LISTENER = change -> {
        try {
            nativeFocusChanged(change);
        } catch (Throwable ignored) {
            // Native side not registered (e.g. a diagnostic run): nothing to tell.
        }
    };

    /** The one AudioManager, always from the APPLICATION context: focus is keyed to the manager instance, so a manager
     *  taken from a recreated Activity could not abandon what the old one requested. */
    private static AudioManager manager(Context context) {
        if (sManager == null) {
            Context app = context.getApplicationContext();
            sManager = (AudioManager) (app != null ? app : context).getSystemService(Context.AUDIO_SERVICE);
        }
        return sManager;
    }

    /** True when focus was granted. A refusal (e.g. mid-call) is reported as false so the sink stays paused. */
    public static synchronized boolean request(Context context) {
        try {
            AudioManager am = manager(context);
            if (am == null) return false;
            if (sRequest == null) {
                AudioAttributes attrs = new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_GAME)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                        .build();
                sRequest = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                        .setAudioAttributes(attrs)
                        .setOnAudioFocusChangeListener(LISTENER)
                        .build();
            }
            return am.requestAudioFocus(sRequest) == AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
        } catch (Throwable t) {
            return false;
        }
    }

    public static synchronized void abandon(Context context) {
        try {
            if (sRequest == null) return;
            AudioManager am = manager(context);
            if (am != null) am.abandonAudioFocusRequest(sRequest);
        } catch (Throwable ignored) {
        }
    }
    /** AudioManager.AUDIOFOCUS_* code: 1 gain, -1 loss, -2 transient loss, -3 transient loss that may duck. */
    private static native void nativeFocusChanged(int change);
}
