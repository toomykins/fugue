// A process that holds a password or a sign-in token keeps others of the same user out of its memory.
#pragma once
#ifdef __linux__
#include <sys/prctl.h>
#elif defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace fugue {

// No core dumps; on Linux also no ptrace and no reads of /proc/<pid>/{environ,mem}. A program started from here is not
// covered: exec undoes it.
inline void closeOwnMemory() {
#ifdef __linux__
    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#elif defined(__APPLE__)
    // macOS has no PR_SET_DUMPABLE; debugger access is governed by macOS code signing.
    const rlimit noCore{0, 0};
    setrlimit(RLIMIT_CORE, &noCore);
#endif
}

}  // namespace fugue
