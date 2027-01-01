#!/bin/sh
# Builds and tests fugue-qt inside the KDE Flatpak SDK and the QtWebEngine base app, for a host whose distribution Qt
# is older than 6.7 (Ubuntu 24.04 ships 6.4).
#
#   tools/sdk.sh configure [cmake args]   configure the build directory
#   tools/sdk.sh build [ninja args]       configure if needed, then build
#   tools/sdk.sh test [ctest args]        run ctest on a private Xvfb display started on the host
#   tools/sdk.sh shell                    a shell in the SDK with the same environment
#
# The SDK has no libsodium, which joining OpenDream servers needs, so `configure` builds one release of it into
# <build directory>/deps, once. The source is downloaded, unless <build directory>/deps holds it already, and used only if
# its checksum is right. Without a network Fugue is built without that part.
#
# FUGUE_SDK_BUILD (build directory, default build), FUGUE_SDK_JOBS (default 2) and FUGUE_SDK_VERSION (default 6.11)
# override the defaults. Needs, once:
#   flatpak install --user flathub org.kde.Sdk//6.11 io.qt.qtwebengine.BaseApp//6.11
# and, for `test`, the host's Xvfb (Debian/Ubuntu: xvfb).
set -eu

src=$(cd "$(dirname "$0")/.." && pwd)
build=${FUGUE_SDK_BUILD:-$src/build}
case $build in /*) ;; *) build=$src/$build ;; esac
jobs=${FUGUE_SDK_JOBS:-2}
ver=${FUGUE_SDK_VERSION:-6.11}

# The parent directory is shared read-only: in the development tree the tests read fixtures beside fugue-qt/.
# WebEngine's own libraries (snappy, minizip, ...) live in the base app's /app/lib, which the linker and the test
# processes both have to search. The sandbox of web pages is off here only: it needs the session bus. The shipped Flatpak has it.
# No session bus: over it, a file dialog or a link would open on the desktop whatever DISPLAY says.
sdk() {
    script=$1
    shift
    flatpak run --filesystem="$(dirname "$src")":ro --filesystem="$src" --filesystem="$build" --socket=x11 --share=network \
        --no-session-bus --env=LD_LIBRARY_PATH=/app/lib:/app/lib/x86_64-linux-gnu \
        --env=QTWEBENGINEPROCESS_PATH=/app/bin/QtWebEngineProcess --env=QTWEBENGINE_DISABLE_SANDBOX=1 \
        --runtime=org.kde.Sdk//"$ver" --command=sh io.qt.qtwebengine.BaseApp//"$ver" -c "$script" sh "$@"
}

sodium=libsodium-1.0.20
sodium_url=https://github.com/jedisct1/libsodium/releases/download/1.0.20-RELEASE/$sodium.tar.gz
sodium_sha256=ebb65ef6ca439333c2bb41a0c1990587288da07f6c7fd07cb3a18cc18d30ce19

sodium() {
    [ ! -f "$build/deps/lib/libsodium.a" ] || return 0
    mkdir -p "$build/deps"
    if [ ! -f "$build/deps/$sodium.tar.gz" ]; then
        echo "sdk.sh: downloading $sodium" >&2
        sdk 'curl -fsSL --proto "=https" --retry 2 --connect-timeout 20 -o "$1.part" "$2" && mv "$1.part" "$1"' \
            "$build/deps/$sodium.tar.gz" "$sodium_url" ||
            { echo "sdk.sh: no $sodium, so no OpenDream servers in this build" >&2; return 0; }
    fi
    echo "$sodium_sha256  $build/deps/$sodium.tar.gz" | sha256sum -c --quiet - ||
        { echo "sdk.sh: $build/deps/$sodium.tar.gz is not the file it should be; remove it" >&2; exit 1; }
    echo "sdk.sh: building $sodium" >&2
    sdk 'cd "$1" && tar xzf "$2.tar.gz" && cd "$2" &&
        ./configure --prefix="$1" --disable-shared --enable-static --with-pic --disable-dependency-tracking &&
        make -j "$3" && make install' "$build/deps" "$sodium" "$jobs" >"$build/deps/$sodium.log" 2>&1 ||
        { tail -n 20 "$build/deps/$sodium.log" >&2; exit 1; }
}

configure() {
    sodium
    # The per-test Xvfb launcher cannot run in the SDK, which has no Xvfb; `test` provides one display instead.
    sdk 'cd "$1" && b=$2 && shift 2 && cmake -G Ninja -S . -B "$b" "-DCMAKE_PREFIX_PATH=/app;$b/deps" -DFUGUE_TEST_XVFB=OFF "$@"' \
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
