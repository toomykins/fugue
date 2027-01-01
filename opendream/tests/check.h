// One line for each thing that was checked. The program's exit code is `failed != 0`.
#pragma once
#include <cstdio>

static int failed;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failed++;
}
