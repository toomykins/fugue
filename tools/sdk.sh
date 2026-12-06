#!/bin/sh
# Builds and tests fugue-qt inside the KDE Flatpak SDK and the QtWebEngine base app, for a host whose distribution Qt
# is older than 6.7 (Ubuntu 24.04 ships 6.4).
#
#   tools/sdk.sh configure [cmake args]   configure the build directory
#   tools/sdk.sh build [ninja args]       configure if needed, then build
#   tools/sdk.sh test [ctest args]        run ctest on a private Xvfb display started on the host
#   tools/sdk.sh shell                    a shell in the SDK with the same environment
#
# FUGUE_SDK_BUILD (build directory, default build), FUGUE_SDK_JOBS (default 2) and FUGUE_SDK_VERSION (default 6.10)
# override the defaults. Needs, once:
#   flatpak install --user flathub org.kde.Sdk//6.10 io.qt.qtwebengine.BaseApp//6.10
# and, for `test`, the host's Xvfb (Debian/Ubuntu: xvfb).
set -eu

src=$(cd "$(dirname "$0")/.." && pwd)
build=${FUGUE_SDK_BUILD:-$src/build}
case $build in /*) ;; *) build=$src/$build ;; esac
jobs=${FUGUE_SDK_JOBS:-2}
ver=${FUGUE_SDK_VERSION:-6.10}

# The parent directory is shared read-only: in the development tree the tests read fixtures beside fugue-qt/.
# WebEngine's own libraries (snappy, minizip, ...) live in the base app's /app/lib, which the linker and the test
# processes both have to search. Chromium's own sandbox cannot start inside Flatpak's, as in the shipped Flatpak.
sdk() {
    script=$1
    shift
    flatpak run --filesystem="$(dirname "$src")":ro --filesystem="$src" --filesystem="$build" --socket=x11 --share=network \
        --env=LD_LIBRARY_PATH=/app/lib:/app/lib/x86_64-linux-gnu \
        --env=QTWEBENGINEPROCESS_PATH=/app/bin/QtWebEngineProcess --env=QTWEBENGINE_DISABLE_SANDBOX=1 \
        --runtime=org.kde.Sdk//"$ver" --command=sh io.qt.qtwebengine.BaseApp//"$ver" -c "$script" sh "$@"
}

configure() {
    # The per-test Xvfb launcher cannot run in the SDK, which has no Xvfb; `test` provides one display instead.
    sdk 'cd "$1" && b=$2 && shift 2 && cmake -G Ninja -S . -B "$b" -DCMAKE_PREFIX_PATH=/app -DFUGUE_TEST_XVFB=OFF "$@"' \
        "$src" "$build" "$@"
}

cmd=${1:-build}
[ $# -gt 0 ] && shift
case $cmd in
configure) configure "$@" ;;
build)
    [ -f "$build/build.ninja" ] || configure
    sdk 'cd "$1" && shift && ninja -C . -j "$@"' "$build" "$jobs" "$@"
    ;;
test)
    command -v Xvfb >/dev/null || { echo "sdk.sh: Xvfb not found on the host" >&2; exit 1; }
    fd=$(mktemp)
    Xvfb -displayfd 3 -nolisten tcp -screen 0 1920x1080x24 3>"$fd" 2>/dev/null &
    xvfb=$!
    trap 'kill "$xvfb" 2>/dev/null; rm -f "$fd"' EXIT INT TERM
    n=0
    while [ ! -s "$fd" ] && [ $n -lt 50 ]; do sleep 0.1; n=$((n + 1)); done
    [ -s "$fd" ] || { echo "sdk.sh: Xvfb did not start" >&2; exit 1; }
    DISPLAY=:$(cat "$fd") sdk 'cd "$1" && shift && ctest --output-on-failure "$@"' "$build" "$@"
    ;;
shell) sdk 'cd "$1" && exec bash' "$build" ;;
*)
    echo "usage: $0 configure|build|test|shell [args]" >&2
    exit 2
    ;;
esac
