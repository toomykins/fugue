// Android's record of why the previous process ended (see shell/exitinfo.h, FugueExitInfo.java). Android-only.
#pragma once
#include <QtGlobal>
#ifdef Q_OS_ANDROID
#include "shell/exitinfo.h"

namespace fugue::app {

// Reads the exit records once (the first call, any thread with a JVM) and caches them for the process's lifetime: the banner and
// the Logs viewer share it. On API < 30, or when the call fails, `available` is false and `error`/`api` say why.
const shell::exitinfo::Info& androidExitInfo();

}  // namespace fugue::app
#endif