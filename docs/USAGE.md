# Usage

## Commands

```bash
fugue-qt                              # release build: the launcher window (server list, sign-in)
fugue-qt pager byond://host:port      # the launcher with a server preselected
fugue-qt pager -join host:port        # headless: join and stream the client's log
fugue-qt client --connect host:port   # open the game window directly (as a guest)
fugue-qt --help                       # options (also `pager --help`, `client --help`)
fugue-qt webcheck                     # self-test: starts WebEngine, runs one page and prints "webcheck ok" (install checks)
fugue-qt --version                    # prints e.g. "fugue-qt 0.5.6" (accepted by every mode; also `fugue-qt version`)
```

On macOS, use `Fugue.app/Contents/MacOS/Fugue` in place of `fugue-qt`, or open the app from Finder.

* `pager -list` prints the saved server list and a readiness checklist. `pager -dry-run -join host:port` prints the
  command that would run.
* `pager -warm -join host:port` downloads the world's whole resource list into the cache and exits. The launcher
  window has the same action, **Download resources**.
* `pager -login -account <key>` signs in with a BYOND account, `pager -logout` signs out. With `-ss14` both mean the Space
  Station 14 account: `pager -login -ss14 -account <name>` and `pager -logout -ss14`. The password, and an SS14 account's
  two-factor code, come from the environment (see below) or a prompt and are stored nowhere. The launcher window has the
  same; see [Accounts](#accounts).
* `pager -install-desktop` adds Fugue to the Linux application menu and makes it the handler for `byond://` links. It
  writes only under `$XDG_DATA_HOME` (default `~/.local/share`). On Windows it registers the URL handler under
  `HKEY_CURRENT_USER\Software\Classes\byond` instead (no administrator rights or Start menu shortcut), as
  `"<exe>" pager --url "%1"`. In `--url` mode the link must be the only argument; a link holding a quote, a space or a
  control character is refused rather than split into pager flags.
  On macOS, copy `Fugue.app` to Applications and open it to register `byond://` links instead.
* Installed or symlinked under the name `dreamseeker`, the binary accepts DreamSeeker's own command line, for example
  `dreamseeker "byond://host:port" -pager`, so existing launch scripts and `byond://` handlers work.
* `ss14://host[:port]` and `ss14s://host` are OpenDream servers (port 1212 and 443 when left out). Fugue
  starts itself once more as `fugue-qt opendream`, which translates and opens the game window. Only Linux builds can do
  this so far; others list such servers but cannot join them. No desktop entry makes Fugue the handler of `ss14://` links;
  add such a server in the launcher, or give the address on the command line.
* The page of an `ss14://` server in the launcher shows what the server says of itself: name, players, tags, description and
  links, all as plain text. It also says when the server runs an engine version that this Fugue does not know, since joining
  it would fail. Fugue asks the server when you open its page or add it, at most once a minute, and never in the background.
* A game started from the launcher, or as `dreamseeker`, plays as the signed-in account. `client --connect`,
  and `--state-dir` runs play as a guest unless `--account` names one.
* Closing the launcher window while a game runs hides it to a tray icon (Open Fugue, Exit) and the game keeps running;
  the window comes back when the game ends. A desktop with no tray, such as GNOME without an AppIndicator extension,
  minimizes it instead. **Exit**, in the gear menu or the tray (or Cmd+Q on macOS), asks before it closes a running game.
* Starting Fugue again, or clicking a link, while the launcher runs shows the running launcher (and opens the link there)
  instead of starting a second one. If that one does not answer, Fugue waits
  10 seconds at most and then goes on without it.
* A link clicked while no launcher runs starts the game without the launcher window, if you are signed in with the account
  that the server uses, or have chosen to play as a guest there. The launcher window opens instead when something is left for
  you: you never chose, the sign-in has ended, **Sign in automatically when Fugue starts** is off (BYOND only), the link is
  not the address of a server, or the settings cannot be read. It also opens after a game that ended with an error, and says so.
  Without a display such a link does what `-join` does.
* **Preferences > Clear cache** removes the saved sign-ins of both accounts, the remembered guest choices, downloaded game
  resources and OpenDream files, the storage of web pages and the login keys (`cauth.txt`). It keeps `pager.json`, `key.txt`
  and the machine ids. It also signs a saved SS14 account out at its account service, and says so if that did not work. It
  is refused while a game runs.

## Accounts

`byond://` servers use a BYOND account and `ss14://` servers a Space Station 14 account. The two have nothing to do with each
other: each has a row of its own under the server list, with **Sign in**, **Sign out** and **Play as guest**, and a server is
only ever told of its own kind. You can play as a guest on servers that allow it.

| | BYOND | Space Station 14 |
|---|---|---|
| How long a sign-in lasts | no end that Fugue knows of | until the day the launcher shows; joining a server renews it in time |
| **Sign out** | the saved sign-in stays on this computer, so signing in again needs no password | the account is removed from this computer and signed out at the account service |
| Signing in as somebody else | the other saved sign-ins stay | the account from before is signed out at the account service |
| **Clear cache** | removes all saved sign-ins | as **Sign out** |

An SS14 sign-in also ends when the account service does not accept it any more. Fugue finds that out at the next join and asks
you to sign in again. If the service cannot be reached when an account is to be signed out, the account is removed from this
computer all the same, and the launcher shows until when the sign-in stays valid at the service.

## Screenshots

`.screenshot auto` saves the default map to `<state dir>/screenshots/` as
`<world name> YYYY-MM-DD HHMMSS.png` and reports the path in chat. Captures within
the same second get numbered suffixes. `.screenshot` or **Client > Screenshot...**
opens a PNG save dialog instead. The built-in skin binds these to **F2** and
**Shift+F2**, respectively; world skins can supply their own bindings.

Screenshots contain the last complete map composition at native resolution,
including HUD and effects, without display zoom, letterboxing, window chrome or
the performance overlay. A map that has not rendered a complete frame cannot be
captured.

## For server operators

Fugue announces itself in two ways. Its `client.computer_id` always satisfies `text2num(computer_id) % 1000 == 523`, and
`winget(src, null, "fugue-version")` answers `fugue-qt <version>` (a development build answers `fugue-qt <version>-dev`),
where stock DreamSeeker answers the empty string. The rest of the computer id is made from the name of the player's key, so it
is the same on every computer where that key is used and differs between keys on one computer; a guest's belongs to the
installation. `winget` waits for the client's reply, so call it from a `spawn()`:

```dm
/client/New()
	. = ..()
	spawn()
		var/v = winget(src, null, "fugue-version")
		if(v)
			log_admin("[key] is using [v]")
```

Both are disclosure, not enforcement (see [SECURITY.md](../SECURITY.md)).

## State directories

All under `$HOME` on Linux/macOS, or `%USERPROFILE%` on Windows when `HOME` is unset. Thus a normal Windows install uses
`C:\Users\<user>\.fugue`. An explicit `HOME` still wins, including in tests. Windows also searches
`Documents/BYOND/cfg/key.txt` and `Documents/BYOND/key.txt` for existing keys.

The table uses `~` for this home directory:

| Path | Contents |
|---|---|
| `~/.fugue/` | `pager.json` (server list, settings), `identity-<key>` (cached sign-ins), `key.txt`, `byond-sid` and `sid` (machine ids; `sid` is the one servers see of a guest, and lives under `$XDG_STATE_HOME/fugue/` when that is set), `cauth.txt` (login-certificate cache), `macros.dmf` and `macros/<host>_<port>/macros.dmf` (global and per-server user macros), `qt/` (launcher flags such as the remembered guest choices), `opendream/` (`ss14-account`: the SS14 sign-in; the files that OpenDream servers sent), `screenshots/` (automatic map PNGs), `rsc/<host>_<port>/` (the resource cache, one store per server), `audio.log`, `session.log` (why each game session ended), `client.log` |
| `~/.byond/cfg/key.txt` | an existing BYOND key, imported at sign-in. If that file exists, sign-in updates it in place. |

## Environment

A command-line flag, where one exists, wins.

| Variable | Meaning |
|---|---|
| `FUGUE_AUDIO` | audio sink; same as `--audio` |
| `FUGUE_GPU_BACKEND` | the graphics backend of the whole window: `d3d11`, `d3d11-warp` (software) on Windows; `metal` on macOS; `opengl`, `vulkan` everywhere; `opengl-llvmpipe`, `vulkan-lavapipe` (Mesa's software renderers) on Linux. Default: `vulkan` on Windows or `d3d11` on a machine without Vulkan, `metal` on macOS or `opengl` where Metal is missing; on Linux the first of hardware `vulkan`, hardware `opengl`, `opengl-llvmpipe`, `vulkan-lavapipe` that can create a device (the client probes each in a child process at start-up; a software winner is reported on the map). Qt's `QSG_RHI_BACKEND` is overwritten with its API at start-up. A software backend also draws web pages in software (Chromium's `--disable-gpu`, added to `QTWEBENGINE_CHROMIUM_FLAGS`). On Wayland, Vulkan presents without vsync (Wayland compositors do not tear): KWin otherwise holds Vulkan's vsync presents to about 15-20 frames a second while the screen is captured or streamed (e.g. Sunshine) |
| `FUGUE_APPEARANCE_GC` | `0`: keep every appearance the server ever sent (default: erase the unreferenced ones and ask for them back with c2s 0x000c, as stock does; `model/appgc.h`) |
| `FUGUE_IDENTITY` | path of the identity file to log in with |
| `FUGUE_PAGER_CONFIG` | path of `pager.json` |
| `FUGUE_BYOND_SID` | path of the `byond-sid` file |
| `FUGUE_KEYTXT` | path of the `key.txt` to use |
| `FUGUE_OPENDREAM` | another program for OpenDream servers, run as `<program> opendream ...` (default: `fugue-qt` itself) |
| `FUGUE_SS14_AUTH` | another SS14 account service, https only except on this machine |
| `FUGUE_CLIENT` | client binary the launcher starts (default: itself) |
| `FUGUE_BYOND_PASSWORD` | BYOND password for `pager -login`; never passed on to the client |
| `FUGUE_SS14_PASSWORD` | SS14 password for `pager -login -ss14`; never passed on |
| `FUGUE_SS14_CODE` | two-factor code for `pager -login -ss14`, used if the account needs one; never passed on |
| `ROBUST_AUTH_TOKEN`, `ROBUST_AUTH_SERVER`, `ROBUST_AUTH_USERID` | an SS14 sign-in from another launcher; joins use it before the saved one, and Fugue does not save it |
| `FUGUE_FONT_DIR` | a folder holding DreamSeeker's bitmap font files, looked in first (see below) |

## Map text fonts

DreamSeeker draws map text in Windows bitmap fonts: Small Fonts (`smalle.fon`, the face most SS13 servers use for
chat over heads and screen text), MS Sans Serif (`sserife.fon`, the default) and Courier (`coure.fon`). Fugue does not
include them. It reads the host's copies from `$FUGUE_FONT_DIR`, `~/.fugue/fonts`, Windows' font folder or Wine's
font folder (`/usr/share/wine/fonts`, from the `fonts-wine` package on Debian and Ubuntu; `/opt/wine-*/share/wine/fonts`;
on macOS also Homebrew's and the Wine app bundles' font folders, `~/Library/Fonts` and `/Library/Fonts`),
and prints `[maptext] bitmap face from <path>` for each one it finds. Without them, text is laid out the same way but
drawn in a stand-in face. Wine's files only have Small Fonts at 7pt, so smaller Small Fonts text is drawn in the
stand-in. A file whose character widths differ from the ones Fugue lays the text
out with is not used for that size, so letters never overlap or drift apart. Under Flatpak, `~/.fugue` is
`~/.var/app/io.github.toomykins.Fugue/.fugue`.

## Audio

Fugue plays Standard MIDI Files (formats 0 and 1 with ticks per quarter note) through a built-in synthesizer.
It needs no external MIDI device or soundfont. Programs in the same General MIDI instrument family share a tone,
so instruments can sound different from DreamSeeker. Format 2 and SMPTE timing are unsupported.

Fugue also plays Ogg Vorbis, WAV, MP3 and, when it was built with libopenmpt, tracker modules (MOD, S3M, XM, IT). The
format is found from the file's bytes, not its name, so MP3 data in a `.ogg` file plays. MP3 files over 16 MB are refused.
An Ogg or MP3 file that would decode to more than about 68 seconds of 44.1 kHz stereo is streamed: it is decoded while it
plays, so a long song costs the size of its file in memory, not 100 MB of samples. A streamed sound only plays forward, so
a negative frequency plays it forward and ping-pong repeat loops it.

`--audio` or `FUGUE_AUDIO` selects the sink:

* `auto` (default): Core Audio on macOS; the default playback device via waveOut on Windows; on Linux, tries `pw-play`, then `paplay`, then `aplay`
* `none`
* `wav:<path>`: write a WAV file instead of playing
* `cmd:prog,arg,...`: Linux/macOS only; pipe raw signed 16-bit little-endian stereo PCM to a command

Every `[audio]` line (which sink opened, why earlier candidates failed, refused files) is also written to `audio.log`
in the state directory, which helps when Fugue is started from a menu with no terminal.

When the connection drops, Fugue does what DreamSeeker does: it says so in the output pane and tries once more after
10 seconds, but not after a kick or a timeout. After a world reboot it logs in again by itself. Client > Reconnect (in
the menu behind the window icon at the top left) or a `.reconnect` command reconnects by hand. Each session's end, and
why, is appended to `session.log` in the state directory.
