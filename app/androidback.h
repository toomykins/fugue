// Android Back handling for the game screen (decision in app/backdecision.h). Android-only.
#pragma once
#include <QtGlobal>
#ifdef Q_OS_ANDROID
class QWidget;
namespace fugue::app {

// The game window (SkinWindow): while it exists, Back with no popup open asks "Disconnect and quit?" instead of finishing the
// activity. Call on the GUI thread; the window's destruction clears it.
void androidBackSetGameWindow(QWidget* window);

// The Android UI thread's question "does native consume this Back?". Decides, queues the action on the GUI thread, logs
// "[android] back: ..." and returns true when consumed.
bool androidBackHandle();

}  // namespace fugue::app
#endif