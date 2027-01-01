// Android-only native gamepad backend (Qt Gamepad module does not exist for Qt 6.11; Android InputDevice events are
// bridged from FugueGamepadInput.java). Desktop does not compile this.
#pragma once
#include <QtGlobal>
#ifdef Q_OS_ANDROID

namespace fugue::shell {
class FocusFilter;
class SkinWindow;
}  // namespace fugue::shell

namespace fugue::app {

// Registers the JNI callbacks, creates the active-pad tracker and starts the Android input-device listener.
void startAndroidGamepad(fugue::shell::FocusFilter* filter, fugue::shell::SkinWindow* window);

// Releases every held virtual direction/button, unregisters the Android listener and destroys the tracker.
void stopAndroidGamepad();

}  // namespace fugue::app
#endif
