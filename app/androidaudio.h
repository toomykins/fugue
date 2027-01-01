// Android audio glue: forwards the Qt application state and audio-focus events to audio::PlayGate, and installs the
// focus hook that lets the Qt-free AAudio sink request/abandon focus through Java (FugueAudioFocus).
// Android-only (compiled only into the Android app target).
#pragma once
#include <QtGlobal>
#ifdef Q_OS_ANDROID

namespace fugue::app {

// After QApplication exists and before the first audio::Player is constructed. Safe to call more than once.
void androidInstallAudio();

}  // namespace fugue::app
#endif
