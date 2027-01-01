// Android start screen: server address + BYOND sign-in shown when no explicit target is supplied.
// Android-only (compiled only into the Android app target).
#pragma once
#include <string>
#include <QString>

namespace fugue::app {

struct AndroidStartResult {
    enum Action { Cancel, Connect, Guest };
    Action action = Cancel;
    std::string target;      // normalized host:port returned by pager::parseTarget
    std::string account;     // hub-spelled account for Connect; empty for Guest
    std::string keyTxtPath;  // app-private key.txt path for Connect
};

// Runs the modal start dialog on the GUI thread. stateDir is the app-private QStandardPaths::AppDataLocation.
AndroidStartResult runAndroidStartDialog(const QString& stateDir);

}  // namespace fugue::app
