package io.github.toomykins.fugue;

import android.content.Context;
import android.hardware.input.InputManager;
import android.os.Handler;
import android.os.Looper;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

/**
 * Android gamepad event source for Fugue.
 *
 * <p>Installed by FugueActivity; started from native code after JNI callbacks are registered. Reports connected/
 * disconnected gamepads and raw mapped gamepad key/axis events to C++ (app/androidgamepad.cpp), where the pure
 * mapping (deadzone/hysteresis, virtual arrow keys, face-button map, zoom throttle, active-pad selection) lives.
 * Events are only consumed here; no game logic lives in Java.
 */
public final class FugueGamepadInput {
    private FugueGamepadInput() {}

    private static Context sAppContext;
    private static InputManager sInputManager;
    private static Handler sHandler;
    private static boolean sStarted;

    private static final InputManager.InputDeviceListener sListener = new InputManager.InputDeviceListener() {
        @Override
        public void onInputDeviceAdded(int deviceId) {
            notifyDevice(deviceId);
        }

        @Override
        public void onInputDeviceRemoved(int deviceId) {
            nativeOnGamepadDisconnected(deviceId);
        }

        @Override
        public void onInputDeviceChanged(int deviceId) {
            notifyDevice(deviceId);
        }
    };

    /** Called from FugueActivity.onCreate; stores the application context only (no native calls yet). */
    public static void install(Context context) {
        if (context == null) return;
        sAppContext = context.getApplicationContext();
        if (sHandler == null) sHandler = new Handler(Looper.getMainLooper());
    }

    /** Registers the input-device listener and reports already-connected gamepads. Called from native start. */
    public static void start() {
        Handler handler = sHandler;
        if (handler == null) return;
        handler.post(() -> {
            if (sStarted) return;
            Context ctx = sAppContext;
            if (ctx == null) return;
            InputManager im = (InputManager) ctx.getSystemService(Context.INPUT_SERVICE);
            if (im == null) return;
            sInputManager = im;
            sStarted = true;
            sInputManager.registerInputDeviceListener(sListener, handler);
            int[] ids = sInputManager.getInputDeviceIds();
            if (ids != null) {
                for (int id : ids) notifyDevice(id);
            }
        });
    }

    /** Unregisters the input-device listener. Called from native stop. */
    public static void stop() {
        Handler handler = sHandler;
        if (handler == null) return;
        handler.post(() -> {
            if (sInputManager != null && sStarted) {
                try {
                    sInputManager.unregisterInputDeviceListener(sListener);
                } catch (Throwable ignored) {
                }
            }
            sStarted = false;
            sInputManager = null;
        });
    }

    private static void notifyDevice(int deviceId) {
        InputManager im = sInputManager;
        if (im == null) return;
        InputDevice device = im.getInputDevice(deviceId);
        if (device == null) return;
        if (!isGamepadCapable(device.getSources())) return;
        String name = device.getName();
        if (name == null || name.isEmpty()) name = "unknown";
        nativeOnGamepadConnected(deviceId, name);
    }

    private static boolean isGamepadCapable(int sources) {
        return (sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (sources & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (sources & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD;
    }

    /** Key events from hardware d-pads may carry SOURCE_DPAD rather than SOURCE_GAMEPAD/SOURCE_JOYSTICK. */
    private static boolean isGamepadKeySource(int source) {
        return isGamepadCapable(source);
    }

    /** Analog stick motion is only delivered by joystick/gamepad sources; keep SOURCE_DPAD out of motion routing. */
    private static boolean isJoystickMotionSource(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    private static boolean isMappedKey(int keyCode) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_DPAD_UP:
            case KeyEvent.KEYCODE_DPAD_DOWN:
            case KeyEvent.KEYCODE_DPAD_LEFT:
            case KeyEvent.KEYCODE_DPAD_RIGHT:
            case KeyEvent.KEYCODE_DPAD_UP_LEFT:
            case KeyEvent.KEYCODE_DPAD_UP_RIGHT:
            case KeyEvent.KEYCODE_DPAD_DOWN_LEFT:
            case KeyEvent.KEYCODE_DPAD_DOWN_RIGHT:
            case KeyEvent.KEYCODE_BUTTON_A:
            case KeyEvent.KEYCODE_BUTTON_B:
            case KeyEvent.KEYCODE_BUTTON_X:
            case KeyEvent.KEYCODE_BUTTON_Y:
            case KeyEvent.KEYCODE_BUTTON_START:
            case KeyEvent.KEYCODE_BUTTON_SELECT:
                return true;
            default:
                return false;
        }
    }

    /** Returns true when the event was a mapped gamepad event consumed for native handling. */
    public static boolean handleKeyEvent(KeyEvent event) {
        if (!sStarted || event == null) return false;
        if (!isGamepadKeySource(event.getSource())) return false;
        int keyCode = event.getKeyCode();
        if (!isMappedKey(keyCode)) return false;
        int action = event.getAction();
        if (action == KeyEvent.ACTION_DOWN || action == KeyEvent.ACTION_UP) {
            nativeOnGamepadKey(event.getDeviceId(), keyCode, action);
        }
        return true;
    }

    /** Returns true when the event was a gamepad joystick motion event consumed for native handling. */
    public static boolean handleMotionEvent(MotionEvent event) {
        if (!sStarted || event == null) return false;
        if (!isJoystickMotionSource(event.getSource())) return false;
        float lx = event.getAxisValue(MotionEvent.AXIS_X);
        float ly = event.getAxisValue(MotionEvent.AXIS_Y);
        float rx = event.getAxisValue(MotionEvent.AXIS_Z);
        float ry = event.getAxisValue(MotionEvent.AXIS_RZ);
        if (rx == 0.0f) rx = event.getAxisValue(MotionEvent.AXIS_RX);
        if (ry == 0.0f) ry = event.getAxisValue(MotionEvent.AXIS_RY);
        float hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X);
        float hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        nativeOnGamepadMotion(event.getDeviceId(), lx, ly, rx, ry, hatX, hatY);
        return true;
    }

    /** True when a browser popup sheet is open: native queues its close on the Qt GUI thread and Back is consumed. */
    static boolean backPressed() {
        try {
            return nativeBackPressed();
        } catch (Throwable t) {
            return false;
        }
    }

    static boolean hasOpenPopup() {
        try {
            return nativeHasOpenPopup();
        } catch (Throwable t) {
            return false;
        }
    }

    private static native boolean nativeBackPressed();
    private static native boolean nativeHasOpenPopup();
    private static native void nativeOnGamepadConnected(int deviceId, String name);
    private static native void nativeOnGamepadDisconnected(int deviceId);
    private static native void nativeOnGamepadKey(int deviceId, int keyCode, int action);
    private static native void nativeOnGamepadMotion(
            int deviceId, float lx, float ly, float rx, float ry, float hatX, float hatY);
}
