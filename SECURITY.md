# Security

* Fugue is unofficial and not affiliated with BYOND.
* It signs in to BYOND accounts the way DreamSeeker does, over BYOND's own undocumented mechanism. BYOND may change or
  block it at any time, and since it does not use TLS, Fugue is no safer than stock.
* The cached identity files (`identity-<key>`) and `key.txt` under `~/.fugue` act like credentials: anyone with a copy
  can sign in as you. Fugue writes them owner-only (mode 0600 on Unix; a protected owner/SYSTEM ACL on Windows). Keep them private and do not share or commit them. If
  an existing `key.txt` is found elsewhere, for example under `~/.byond/cfg`, sign-in updates that file in place, again
  owner-only. Windows resource-cache files inherit the user profile's ACL; do not put the state directory in a public share.
* Pages from a game server are shown by QtWebEngine, which is built on Chromium, and run in processes of their own:
  * In the Linux Flatpak, Flatpak starts these processes in a second sandbox. They cannot see the saved sign-ins, `key.txt` or
    the network. Fugue loads what a page asks for and passes its clicks on to the game. Flatpaks of Fugue before 0.7.0 ran
    pages without this sandbox, with the same access as Fugue itself, so please update.
  * The AppImage, the builds for Windows and macOS, and your own builds use Chromium's own sandbox. Some Linux systems forbid
    the user namespaces that it needs. The AppImage does not start there, and offers to add the permission for its own file
    where the system has AppArmor; the permission stays in `/etc/apparmor.d` until you remove it. Your own build may
    not start there either, or says on its error output that pages have less protection. Your own release builds of versions
    before 0.7.0 did this everywhere, without saying so. Setting `QTWEBENGINE_DISABLE_SANDBOX` switches the sandbox off and
    gives pages the access that Fugue has. Do not do this if you join servers that you do not trust.
* Passwords and two-factor codes are typed in the launcher, or read by `pager -login` from a prompt or from the environment
  variables `FUGUE_BYOND_PASSWORD`, `FUGUE_SS14_PASSWORD` and `FUGUE_SS14_CODE`. Fugue stores them nowhere, writes them to no
  log, puts them on no command line, and starts no other program with those variables set.
* What a BYOND account (`byond://` servers) sends, and to whom:
  * BYOND's hub, `hub.byond.com`: when you sign in, the name of your key, hashes of your password and this computer's id. The
    answer is your key block, from which Fugue takes your identity. When you join a server that is on the hub, Fugue also asks
    the hub to vouch for that login.
  * The game server: the login record that DreamSeeker sends, which holds the name of your key and your identity,
    and a computer id. Fugue makes that id from the name of the key, so it is the same on every computer where you use the key;
    only a guest's id belongs to this computer. The server is never sent the password.
  * Kept on this computer: `~/.fugue/identity-<key>`, `key.txt`, and `~/.fugue/cauth.txt` with a login key for each server.
    **Sign out** leaves all of them, so that the next sign-in needs no password. **Clear cache** removes the identity files
    and `cauth.txt`, and leaves `key.txt`.
  * Fugue cannot make BYOND withdraw an identity. If somebody else may have a copy of yours, removing it here does not help.
* What a Space Station 14 account (`ss14://` servers) sends, and to whom:
  * The SS14 account service, `auth.spacestation14.com`, always over https with its certificate checked: when you sign in, the
    name, the password and the two-factor code. They reach the process that signs in, `fugue-qt opendream`, on its standard
    input. The answer is a token. The token goes to that service again when Fugue renews it (at a join, once it has 15 days
    or less left), when you join a server, and when it is signed out.
  * The game server: the name of the account, or the name you play under as a guest. It asks the account service whether you
    are who you say. It is never sent the password, the code or the token, nor anything of a BYOND account.
  * Kept on this computer: `~/.fugue/opendream/ss14-account`, readable only by you, with the token, the name and id of the
    account, and the day the token ends. Whoever has a copy can play as you.
  * Signing in with an account, signing out and **Clear cache** each sign the account that was saved here before out at the
    account service, so that its token is of no use to anybody. If the service cannot be reached, or refuses, the token stays
    valid there until the day Fugue then shows, though the file is gone from this computer.
  * If you run `fugue-qt opendream sign-in` yourself, use `--code -` and type the code: with `--code <digits>` everybody on
    this computer can read it in the list of processes.
  * Another launcher can hand Fugue a sign-in in the environment variable `ROBUST_AUTH_TOKEN`. Fugue uses it for joins, before
    a saved account, and never saves it, renews it, signs it out or passes it on to the game window.
* The launcher asks an `ss14://` server what it says of itself when you open the server's page or add the server, and at no
  other time. The server then sees your internet address, as with a join, but no account. The answers are read up to 64 KB
  each and shown as plain text; links in them cannot be clicked.
* The `fugue-qt opendream` process also reads the library that an OpenDream server sends, as data only, and shares no memory
  with the launcher or the game window.
* A game server can send the player a file. Fugue never opens one by itself. A file that the game gives to save gets a
  Save As window. For one that the game asks to open, Fugue asks each time whether to save it (the default) or to open it:
  * Only these can be opened: text (`.txt`, `.log`), pictures (`.png`, `.jpg`, `.jpeg`, `.gif`, `.bmp`), sound (`.ogg`,
    `.wav`, `.mp3`) and `.pdf`. The start of the content must fit the extension: a picture that is really a web page can
    only be saved. A text file is recognised as text by its first characters only.
  * Everything else can only be saved, because opening it could run something: programs, scripts, shortcuts, installers,
    archives, office files, web pages, SVG, and files without an extension. So can a name that may hide what a file is, such
    as `x.exe.txt`, or one with characters that are not shown.
  * The program opens a private copy, which only you can read and which is not executable, in Fugue's cache folder
    (`~/.cache/fugue-qt/opened`; `~/.var/app/io.github.toomykins.Fugue/cache/fugue-qt/opened` in the Flatpak). The copies are
    removed when that game window closes, or at the next start if it crashed. Save a file to keep it.
  * On Windows the copy, and every file saved this way where the disk can hold it, carries Windows' mark of a file from the
    internet. A copy that cannot be marked is not opened.
  * A page in one of the game's browser windows can give the player a file too: by a download link, a file that the browser
    does not show, `showSaveFilePicker`, or the Save entries of the browser's right-click menu. It gets the same Save As
    window and can never be opened from it. Such a file may have 64 MB. It arrives in a private temporary folder, which only
    you can read, under a name of Fugue's own, and is removed from there before the window shows.
  * Pages can ask without a click, so a page has one file at a time, and after one that you did not save it must wait: 3
    seconds, and twice as long after each further one, up to 5 minutes. It starts again at 3 seconds after a file that you
    saved, or 3 minutes after the wait was over. Your own click or key in that page (Enter or the space bar) allows it one
    file within the next 10 seconds without a wait. A page that is not shown gets no window. Files that are refused are
    told in the chat, many of them in one line.
  * A frame with the `sandbox` attribute and without `allow-downloads` cannot give files. The browser engine (Chromium)
    refuses them; Fugue has no check of its own for that.
  * Pages cannot choose where a file goes, are not told where it went, and cannot ask for a whole folder of yours.
  * An opened file is still a stranger's file: the program that shows it is as safe as it is up to date.
* A page in one of the game's browser windows can ask for a file of yours, for example to import settings
  (`<input type=file>`, `showOpenFilePicker`). A window whose title says so lets you choose one, or several if the page asks
  for several.
  * The page, and with it the game server, learns the name and the content of the files that you choose, however large they
    are. It does not learn which folder they are in, cannot read any other file, and cannot change one.
  * The browser engine (Chromium) lets a page ask only in the 5 seconds after your own click or key, and after a window that you
    cancelled Fugue waits for another click or key in that page. There is one such window at a time in the whole client, none
    for a page that is not shown, and none while a file from the game waits to be saved. It goes when its page goes or crashes,
    and when the connection to the server ends.
  * Chromium's own pickers (`showSaveFilePicker`, `showOpenFilePicker`, `showDirectoryPicker`) are switched off in every
    frame: they can crash the client, and give a page lasting access to a file. Fugue's own pages have replacements for the
    first two, which do not.
* The messages and questions of a page (`alert`, `confirm`, `prompt`) come in windows whose title says that they are a page's.
  They need no click, and a page can ask again at once, but they do not lock the game's window or the page's own, so such a page
  can be closed. A page that is not shown gets no window. While such a window is up, the other pages of the game stand still.
* After your own click or key a page can open an empty window and write in it (`window.open('')`), as /vg/station does with its
  chat log. It is a page of the game like the one that opened it, under the same rules. Pages cannot open a window with an
  address in it.
* In release builds the client and the `fugue-qt opendream` process disable core dumps on Linux and macOS. On Linux they also
  disable ptrace via `PR_SET_DUMPABLE`; macOS debugger access follows the operating system's code-signing policy (ad-hoc-signed
  local builds do not provide equivalent ptrace protection). The launcher does neither.
* Fugue marks its `computer_id` so server operators can recognise it (see
  [docs/USAGE.md](docs/USAGE.md#for-server-operators)). A modified build could drop the mark, so it is not a security
  guarantee.
