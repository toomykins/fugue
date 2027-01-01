// Chromium's sandbox for web pages.
#pragma once
#include <algorithm>
#include <string>

namespace fugue {

// An AppImage's mount is nosuid, so user namespaces are the only sandbox Chromium can use there, and some systems refuse
// them to programs without a rule of their own (Ubuntu since 23.10). Chromium then ends the program, or goes on without
// saying so and leaves pages only its filter of system calls. True outside an AppImage, and where the caller has
// switched the sandbox off.
bool webSandboxWorks();

// Starts the browser engine, then closes this process's memory in a release build. In this order: Chromium makes the
// namespaces when it starts, and a process with closed memory cannot fill them in. Needs the QApplication.
void startWebEngine();

// Whether the process that page processes come from is in namespaces of its own. Ask after startWebEngine(). True where
// that is not Chromium's doing (Flatpak, other systems) and where the caller has switched the sandbox off.
bool webPagesSandboxed();

// Says what is wrong, in a window if `window`, which offers to add the rule where that helps. Returns the exit code.
int webSandboxRefused(int argc, char** argv, bool window);

// The AppArmor profile that allows the AppImage at this path to make user namespaces. Empty: a path that a profile
// cannot name literally.
inline std::string webSandboxProfile(const std::string& appImage) {
    const bool plain =
        !appImage.empty() && appImage[0] == '/' && std::all_of(appImage.begin(), appImage.end(), [](char c) {
            const unsigned char u = static_cast<unsigned char>(c);
            return u >= 0x20 && u != 0x7f && std::string("\"\\*?[]{}^@,#$").find(c) == std::string::npos;
        });
    if (!plain) return {};
    return "abi <abi/4.0>,\n"
           "include <tunables/global>\n\n"
           "# Lets the Fugue AppImage run web pages in Chromium's sandbox. It restricts nothing.\n"
           "profile io.github.toomykins.Fugue.AppImage \"" +
           appImage + "\" flags=(unconfined) {\n  userns,\n}\n";
}

}  // namespace fugue
