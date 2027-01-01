// The `opendream` mode: plays between an OpenDream server and Fugue's game window, which it starts itself, and signs
// in to SS14. It reads a library the server sends, so it runs as a process of its own and never inside the launcher.
#pragma once

// The exit codes that say what is wrong with an account; the launcher acts on them. Otherwise 0, 1 for any other failure
// and 2 for a bad command line. A game that ends with one of these makes the mode end with 1.
enum OpenDreamExit {
    kOpenDreamNeedsAccount = 10,  // the server only takes players who signed in
    kOpenDreamNeedsCode = 11,     // sign-in: the account needs a two-factor code
    kOpenDreamWrongCode = 12,     // sign-in: that code is wrong
    kOpenDreamSignInEnded = 13,   // the account service does not know the sign-in any more
};

// Begins a line of sign-in, which has worked, when the account it has taken the place of could not be signed out at its
// service. When that one ends follows, as the service wrote it; the usual line for the player says why.
inline constexpr const char* kOpenDreamOldAccount = "old-account ";

// argv[0] is the command line the usage names; the arguments follow. Returns the exit code.
int openDreamMain(int argc, char** argv);
