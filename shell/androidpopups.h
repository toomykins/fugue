// Android-only bridge from the Android UI thread (Back / hardware Escape) and gamepad SELECT to the Qt GUI thread's
// browser popup sheets. Declared only on Android; desktop builds compile nothing here.
#pragma once
#include <QtGlobal>
#ifdef Q_OS_ANDROID
namespace fugue::shell {

// True when at least one visible Android browser popup sheet is open. Safe from the Android UI thread (atomic count).
bool androidHasOpenPopup();

// Qt GUI thread: closes the topmost visible popup sheet through the normal player-close path (closedByPlayer ->
// on-close command/topic). Returns true when a popup was closed; never touches docked controls or hidden pages.
bool androidCloseTopPopupByPlayer(const char* why);

}  // namespace fugue::shell
#endif
