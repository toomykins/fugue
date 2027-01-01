# Fugue

Fugue is a native Linux, macOS and Windows client and launcher for BYOND games, written in C++20 with Qt 6. It replaces DreamSeeker on
servers that run stock BYOND, without a BYOND install and without Wine. It is engineered for /vg/station. It is
unofficial and not affiliated with BYOND.

The Linux build also joins [OpenDream](https://github.com/OpenDreamProject/OpenDream) servers. This support is new; see
[OpenDream servers](#opendream-servers).

**Status:** the rewritten GPU renderer supports terrain, entities, HUDs, lighting and selected effects. BYOND appearance, input and UI parity remain incomplete; see [docs/RENDERING.md](docs/RENDERING.md) for the architecture and limitations.

![Fugue playing /vg/station as the AI, with the camera list and the crew monitor open](docs/images/vgstation.png)

<sub>/vg/station's art is © its contributors under [CC BY-SA 3.0](https://creativecommons.org/licenses/by-sa/3.0/).</sub>

## Install

Download the latest build from the [releases page](https://github.com/toomykins/fugue/releases/latest):

* **Linux:** install from the Flatpak repository, so `flatpak update` and your software centre keep Fugue current. It uses
  KDE's runtime from Flathub:

  ```bash
  flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
  flatpak install --user https://toomykins.github.io/fugue/io.github.toomykins.Fugue.flatpakref
  flatpak run io.github.toomykins.Fugue
  ```

  `fugue.flatpak` on the releases page is the same build for offline installs, but it does not update. To switch from it,
  run `flatpak uninstall --user io.github.toomykins.Fugue` and then the install line above; your sign-ins and cache stay.
  Without Flatpak, download `Fugue-x86_64.AppImage`, allow it to run (`chmod +x Fugue-x86_64.AppImage`) and open it. It
  needs glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36), and does not update itself. Where the system blocks the sandbox
  for web pages, as Ubuntu 24.04 does, Fugue offers on its first start to add the permission it needs.
* **Windows:** `Fugue-windows-x64.zip`. Unzip it and run `Fugue\bin\fugue-qt.exe`. The build is not signed, so Windows
  SmartScreen may ask first: choose "More info", then "Run anyway".
* **macOS:** `Fugue-macos-apple-silicon.zip` or `Fugue-macos-intel.zip`. Unzip it and move `Fugue.app` to Applications.
  The app is not notarized, so the first launch is blocked: open System Settings → Privacy & Security and choose
  "Open Anyway", or run `xattr -dr com.apple.quarantine /Applications/Fugue.app`.

### Android (experimental)

This port is **experimental**, supports arm64 devices running Android 9 or newer, and has no official release builds. Build it
yourself using [the Android instructions in docs/BUILDING.md](docs/BUILDING.md#android-arm64-experimental).

It includes touch controls, gamepad support, native WebView panes, fullscreen display, BYOND sign-in, and audio playback.
Known limits include incomplete BYOND input/UI parity; G3 world screens are placeholders, and find-in-page is a stub.

### Build from source

Details and prerequisites are in [docs/BUILDING.md](docs/BUILDING.md):

```bash
cmake -G Ninja -S . -B build -DFUGUE_RELEASE=ON
cmake --build build --parallel "$(cmake -P cmake/BuildJobs.cmake)"
```

On macOS, follow the [Homebrew and app bundle instructions](docs/BUILDING.md#macos).
For Windows (MSVC + Qt), see [Windows build and packaging](docs/BUILDING.md#windows-x64).
On Linux, you can also build the Flatpak described in [docs/BUILDING.md](docs/BUILDING.md).

## Run

```bash
build/app/fugue-qt                              # the launcher: server list and sign-in
build/app/fugue-qt client --connect host:port   # the game window, as a guest
```

On macOS, open `build/app/Fugue.app`, or run `build/app/Fugue.app/Contents/MacOS/Fugue` with the same arguments.

All options, state directories and environment variables are in [docs/USAGE.md](docs/USAGE.md).

### OpenDream servers

On Linux, add a server by its `ss14://` address in the launcher, or run `fugue-qt pager -join ss14://host:port`. You play as a
guest or with a Space Station 14 account, whichever the server allows. Fugue joins servers that run engine version 299.2.2,
299.2.4 or 299.3.2, and a server's page in the launcher says when it runs another one. The Windows and macOS builds list these
servers but cannot join them yet.

## Documentation

* [docs/BUILDING.md](docs/BUILDING.md): prerequisites, build options, tests, Flatpak
* [docs/USAGE.md](docs/USAGE.md): launcher and client commands, state directories, environment, audio
* [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): modules, threads, the HTML surface, the resource cache
* [SECURITY.md](SECURITY.md): what Fugue stores and how it handles your credentials
* [CONTRIBUTING.md](CONTRIBUTING.md): code layout rules, tests, style
* [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md): third-party code and data

## License

The [Unlicense](LICENSE), except the third-party files listed in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
