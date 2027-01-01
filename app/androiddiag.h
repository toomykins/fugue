// Android-only persistent diagnostics: fugue.log redirection, Qt message handler, crash markers, checkpoints,
// and helpers for the in-app log viewer. Desktop does not compile this file.
#pragma once
#include <QString>

namespace fugue::app {

// Opens <stateDir>/fugue.log (rotating >1 MB to the last ~512 KB), redirects stderr onto it, installs the Qt
// message handler and crash handlers, and writes a run separator with version/device/ABI. Call before clientMain().
void androidDiagSetup(const QString& stateDir);

// Appends a flushed checkpoint line with elapsed time and thread id. Never pass secrets or passwords.
void androidDiagCheckpoint(const QString& text);

// Refreshes the loaded-module snapshot from normal context (safe to call on the GUI thread; double-buffered).
void androidDiagSnapshotModules(const char* reason = nullptr);

// Appends a labeled /proc/self/maps dump to fugue.log (normal context only).
void androidDiagDumpMaps(const char* label);

// Appends the normal-exit marker at the end of the Android main path.
void androidDiagFinish(int rc);

QString androidDiagLogPath(const QString& stateDir);
// True when the previous run ended unexpectedly: its section of fugue.log has a CRASH/TERMINATE marker, or (Android 11+) the
// platform's exit record for the previous process says CRASH, CRASH_NATIVE, ANR, LOW_MEMORY, SIGNALED, ...
bool androidDiagPreviousRunCrashed(const QString& stateDir);
// The exit reason behind that (CRASH_NATIVE, ...), or an empty string when only our own marker said so / nothing did.
QString androidDiagPreviousRunReason();
// Tail of fugue.log + <stateDir>/session.log, labeled and capped to ~maxLines lines.
// Records an account spelling (key as typed, hub-spelled key, ckey) so Logs/Copy redact it literally everywhere.
void androidDiagAddKnownAccount(const QString& account);
QString androidDiagReadTail(const QString& stateDir, int maxLines = 400);

}  // namespace fugue::app
