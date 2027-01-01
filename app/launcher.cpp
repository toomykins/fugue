// fugue-qt: ONE binary, two halves (the pager and the client).
//   fugue-qt pager [flags] [byond://host:port]   the launcher: window by default, headless with -join/-list/-dry-run/...;
//                                                a link alone starts the game, and the window only if something is wrong
//   fugue-qt client --connect host:port ...      the game window (app/main.cpp: clientMain)
//   fugue-qt opendream --join ss14://host ...    plays between an OpenDream server and a game window (opendream/opendream.h)
//   fugue-qt version
//   fugue-qt webcheck                            WebEngine self-test for an installed package (app/webcheck.cpp)
//   dreamseeker "byond://host:port" -pager ...   fugue-qt installed AS DreamSeeker: DreamSeeker's own command line (pager/dsargv.h)
// No subcommand => the build's defaultMode: a FUGUE_RELEASE build is the pager (a player starting it from a menu passes no
// arguments); a development build stays the client.
// A join is `<self> client ...` run as a child with ARGV ONLY; the pager streams the child's log. Closing the pager while the
// game runs hides it to a tray icon (pagerwindow.h); only Exit ends the game.
// The pager reads a password in two places: -login (pager/accountcli.h: a variable or an echo-off prompt) and the Sign in
// window (pager/ui/accountcontrol.h).
// It uses a BYOND password for one hub call (pager/signin.h), an SS14 one as the input of the OpenDream program, wipes it, and
// never passes it on: not via argv, env, a file or a log.
#include <QApplication>
#include <QCoreApplication>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <signal.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "fugue_env.h"
#include "account/store.h"
#include "app/ownmemory.h"
#include "app/websandbox.h"
#include "fugue_version.h"
#ifdef FUGUE_HAVE_OPENDREAM
#include "opendream/opendream.h"
#endif
#include "pager/accountcli.h"
#include "pager/cache.h"
#include "pager/dsargv.h"
#include "pager/hublink.h"
#include "pager/launch.h"
#include "pager/model.h"
#include "pager/opendream.h"
#include "pager/target.h"
#include "pager/ui/accountcontrol.h"
#include "pager/ui/display.h"
#include "pager/ui/instance.h"
#include "pager/ui/pagerwindow.h"
#include "shell/fugueicon.h"
#include "shell/gpubackend.h"
#include "shell/mapwidget.h"
#include "shell/urlopener.h"

int clientMain(int argc, char** argv);    // app/main.cpp
int webcheckMain(int argc, char** argv);  // app/webcheck.cpp

namespace {
using namespace fugue;

#ifdef FUGUE_RELEASE
constexpr bool kRelease = true;
#else
constexpr bool kRelease = false;
#endif

const char* const kNotStarted = "Could not start the game. Open Details to see why.";

const char* kPagerUsage =
    "usage: fugue-qt pager [flags] [byond://host:port]\n"
    "  -join <target>      HEADLESS: join and stream the client's log (byond://host:port, +connect host:port or "
    "host:port)\n"
    "  -account <key>      BYOND key to play as for this run (empty = guest)\n"
    "  -hub                with -join: the target is hub-registered (a saved favourite remembers its own answer)\n"
    "  -dry-run            with -join: print the command that WOULD run and exit\n"
    "  -warm               with -join: pull the world's whole resource list into that server's ~/.fugue/rsc store and "
    "exit (no window)\n"
    "  -list               print the saved server list and this box's readiness checklist, then exit\n"
    "  -login              sign in: fetch the account's key block from the hub (password: $FUGUE_BYOND_PASSWORD or "
    "prompt; stored nowhere)\n"
    "  -logout             sign out of BYOND; the saved sign-in stays on this computer for the next time\n"
    "  -ss14               -login, -logout and -account mean the Space Station 14 account, which ss14:// servers use\n"
    "                      (password: $FUGUE_SS14_PASSWORD or prompt; two-factor code: $FUGUE_SS14_CODE or prompt)\n"
    "  -keytxt <path>      key.txt to use for this run\n"
#ifdef _WIN32
    "  -install-desktop    register Fugue as this user's byond:// handler (HKCU only; no Start menu shortcut)\n"
#elif defined(__APPLE__)
    "                      on macOS, copy Fugue.app to Applications and open it to register byond:// links\n"
#else
    "  -install-desktop    add Fugue (io.github.toomykins.Fugue.desktop + its icon) to this user's menu and make it "
    "the byond:// handler\n"
    "                      (writes under $XDG_DATA_HOME only)\n"
#endif
    "  --url <link>        join one clicked byond:// link; it must be the only argument (the Windows link handler)\n"
    "  --                  everything after is passed to the client verbatim\n";

struct PagerOpts {
    std::string join, account, keytxt, autoJoin, hubAddr;
    bool warm = false;  // -warm: run the client as a headless --prefetch (fill ~/.fugue/rsc) instead of a game window
    bool hub = false, dry = false, list = false, login = false, install = false, help = false, haveAccount = false;
    bool logout = false, ss14 = false;
    bool plain = false;  // no flags: at most a link, which a running pager can take (pager/ui/instance.h)
    double quitAfter = -1;
    std::vector<std::string> pass, positional;
    std::string bad;
};

PagerOpts parsePagerArgs(const std::vector<std::string>& a) {
    PagerOpts o;
    if (!a.empty() && a[0] == "--url") {
        if (auto u = pager::handlerUrl(a, &o.bad)) o.join = *u;
        o.plain = o.bad.empty();
        return o;
    }
    for (size_t i = 0; i < a.size(); i++) {
        std::string s = a[i];
        if (s == "--") {
            o.pass.assign(a.begin() + long(i) + 1, a.end());
            break;
        }
        if (s.size() > 1 && s[0] == '-') {
            std::string n = s.substr(s[1] == '-' ? 2 : 1), val;
            bool hasVal = false;
            if (size_t eq = n.find('='); eq != std::string::npos) {
                val = n.substr(eq + 1);
                n = n.substr(0, eq);
                hasVal = true;
            }
            auto need = [&]() -> std::string {
                if (hasVal) return val;
                if (i + 1 >= a.size()) {
                    o.bad = "flag needs a value: " + s;
                    return {};
                }
                return a[++i];
            };
            if (n == "join")
                o.join = need();
            else if (n == "account") {
                o.account = need();
                o.haveAccount = true;
            } else if (n == "keytxt")
                o.keytxt = need();
            else if (n == "hub")
                o.hub = !hasVal || val != "false";
            else if (n == "dry-run")
                o.dry = true;
            else if (n == "warm")
                o.warm = true;
            else if (n == "list")
                o.list = true;
            else if (n == "login")
                o.login = true;
            else if (n == "logout")
                o.logout = true;
            else if (n == "ss14")
                o.ss14 = true;
            else if (n == "install-desktop")
                o.install = true;
            else if (n == "h" || n == "help")
                o.help = true;
            else if (!kRelease && n == "auto-join")
                o.autoJoin = need();  // dev-only test hook
            else if (!kRelease && n == "quit-after")
                o.quitAfter = std::atof(need().c_str());  // dev-only test hook
            else if (!kRelease && n == "hub-addr")
                o.hubAddr = need();  // dev-only: sign in against a fake hub
            else
                o.bad = "unknown flag: " + s;
            continue;
        }
        o.positional.push_back(s);
    }
    if (o.bad.empty() && o.login && o.logout) o.bad = "-login and -logout exclude each other";
    if (o.bad.empty() && o.ss14 && !o.login && !o.logout)
        o.bad = "-ss14 goes with -login or -logout; a join uses the account its server needs";
    // A bare argument is a server to join: how a clicked byond:// link arrives (`pager %u`; see Click).
    if (o.join.empty() && o.positional.size() == 1) o.join = o.positional[0];
    o.plain = a.size() == o.positional.size() && a.size() <= 1;
    return o;
}

// The prompt for headless -login: echo off on the controlling terminal (via stty).
std::string readPassword(const std::string& question) {
    std::fputs(question.c_str(), stderr);
#ifdef _WIN32
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD old = 0;
    bool tty = GetConsoleMode(input, &old) != 0;
    if (tty && !SetConsoleMode(input, old & ~ENABLE_ECHO_INPUT)) return {};
#else
    termios old{};
    bool tty = ::tcgetattr(STDIN_FILENO, &old) == 0;
    if (tty) {
        termios t = old;
        t.c_lflag &= ~tcflag_t(ECHO);
        ::tcsetattr(STDIN_FILENO, TCSANOW, &t);
    }
#endif
    std::string line;
    for (int c; (c = std::fgetc(stdin)) != EOF && c != '\n';) line.push_back(char(c));
#ifdef _WIN32
    if (tty) {
        SetConsoleMode(input, old);
        std::fputc('\n', stderr);
    }
#else
    if (tty) {
        ::tcsetattr(STDIN_FILENO, TCSANOW, &old);
        std::fputc('\n', stderr);
    }
#endif
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    return line;
}
account::Server resolveTarget(const account::Config& cfg, const std::string& addr, bool hub) {
    int i = cfg.find(addr);
    if (i >= 0) return cfg.servers[size_t(i)];
    account::Server s;
    s.name = s.addr = addr;
    s.hub = hub;
    return s;
}

std::string plainLinkError(const std::string& err) {
    if (err.find("hub WORLD reference") != std::string::npos)
        return "That link names a game on BYOND's hub, which Fugue cannot open yet. It needs an address, like "
               "byond://example.com:1234.";
    return "That link is not the address of a server. Open Details to see why.";
}

// A link clicked while no launcher is open. It starts the game without a window, unless there is something for the player to
// decide or to read; then the window opens with that. With none of these set it needs no window.
struct Click {
    std::string addr;                    // the server, once the link was read
    bool ask = false;                    // the account for it is missing
    std::string problem, detail;         // it was not joined: a sentence for the player, and what goes into the log
    std::optional<pager::GameEnd> game;  // the game has ended, and not because the player closed it
};

// -join, and a clicked link (click set). The exit code.
int joinHeadless(PagerOpts& o, const account::Config& saved, account::Config cfg, const pager::CheckOptions& copt,
                 Click* click) {
    const auto refuse = [click](const std::string& why, const std::string& plain) {
        std::fprintf(stderr, "pager: %s\n", why.c_str());
        if (click) click->problem = plain, click->detail = why;
        return 1;
    };
    std::string err;
    auto addr = pager::parseServer(o.join, &err);
    if (!addr) return refuse(err, plainLinkError(err));
    account::Server srv = resolveTarget(cfg, *addr, o.hub);
    pager::Status st = pager::check(cfg, copt);
    const auto b = pager::blocker(st, srv);
    if (click) {
        click->addr = srv.addr;
        const auto choice = pager::choiceAtStart(cfg.account, false, pager::guestRemembered(), pager::autoSignIn());
        const auto is = pager::accountNow(st, pager::accountFor(srv.addr), choice).state;
        if ((click->ask = pager::needsAccount(st, srv, is))) {
            std::fprintf(stderr, "pager: %s\n", b ? b->c_str() : pager::whySignIn(st, srv).c_str());
            return 1;
        }
    }
    if (b) return refuse(*b, pager::plainBlocker(st, srv).value_or(*b));
    std::vector<std::string> cmd;
    if (o.warm) o.pass.push_back("--prefetch");
    if (!pager::buildCommand(cfg, srv, copt.selfExe, o.pass, &cmd, &err)) return refuse(err, kNotStarted);
    if (o.dry) {
        std::printf("%s\n", pager::displayCommand(cmd).c_str());
        for (const char* const* v = pager::kPasswordVars; *v; v++)
            if (std::getenv(*v))
                std::fprintf(stderr, "(%s is set in this environment; it is withheld from the client)\n", *v);
        return 0;
    }
    cfg.remember(srv);
    account::Config persist = cfg;
    persist.account = saved.account;
    if (!o.keytxt.empty()) persist.keytxt = saved.keytxt;
    std::string serr;
    if (!account::saveConfig(persist, &serr))
        std::fprintf(stderr, "pager: warning: could not save the server list: %s\n", serr.c_str());
    pager::GameEnd end;
    int rc = pager::runHeadless(cmd, stdout, pager::accountFor(srv.addr), &end);
    if (o.warm && rc == 0) {  // record the warm-up time on success
        persist.markPrefetched(srv);
        if (!account::saveConfig(persist, &serr))
            std::fprintf(stderr, "pager: warning: could not save the warm-up time: %s\n", serr.c_str());
    }
    end.guest = pager::joinsAsGuest(st, srv);
    if (click && end.code != 0 && !end.stopped) click->game = end;
    return rc;
}

bool pagerHeadless(const PagerOpts& o) { return o.install || o.list || o.login || o.logout || !o.join.empty(); }

bool pagerOpensWindow(const std::vector<std::string>& args) {
    const PagerOpts o = parsePagerArgs(args);
    return o.bad.empty() && !o.help && (!pagerHeadless(o) || (o.plain && pager::displayNamed()));
}

int pagerMain(int argc, char** argv, const std::vector<std::string>& args) {
    PagerOpts o = parsePagerArgs(args);
    if (!o.bad.empty()) {
        std::fprintf(stderr, "pager: %s\n%s", o.bad.c_str(), kPagerUsage);
        return 2;
    }
    if (o.help) {
        std::fputs(kPagerUsage, stdout);
        return 0;
    }
    const bool headless = pagerHeadless(o);
    // Without a display a clicked link behaves as -join does.
    const bool linked = o.plain && !o.join.empty() && pager::displayNamed();
    std::unique_ptr<QCoreApplication> app;
    // A clicked link starts without the parts for a window, which take their time and a display, and makes a new
    // application once it needs one.
    const auto makeApp = [&](bool window) {
        app.reset();
        if (!window)
            app = std::make_unique<QCoreApplication>(argc, argv);
        else {
            app = std::make_unique<QApplication>(argc, argv);
            QApplication::setWindowIcon(
                fugue::shell::fugueIcon());  // the pager and its dialogs: Fugue's icon (shell/fugueicon.h)
            QGuiApplication::setDesktopFileName(fugue::shell::kDesktopFileName);
        }
        app->setApplicationName("fugue-qt");
        app->setApplicationVersion(fugue::kVersion);
    };
    makeApp(!headless);
    const std::string self = QCoreApplication::applicationFilePath().toStdString();
    pager::RunningPager running(pager::instanceName());
    if (o.plain && running.forward(QString::fromStdString(o.join), 3000)) return 0;

    if (o.install) {
#ifdef __APPLE__
        std::fprintf(stderr,
                     "pager: on macOS, copy Fugue.app to Applications and open it to register byond:// links.\n");
        return 1;
#endif
        // An AppImage runs from a temporary mount, so the menu entry must name the AppImage file itself.
        const QByteArray appImage = qgetenv("APPIMAGE");
        const std::string entryExe = appImage.isEmpty() ? self : appImage.toStdString();
        auto r = pager::installDesktop(entryExe,
                                       fugue::shell::fugueIconPngs());  // Fugue's icon into hicolor (shell/fugueicon.h)
        if (!r.ok) {
            std::fprintf(stderr, "pager: install-desktop: %s\n", r.err.c_str());
            return 1;
        }
        std::printf("wrote %s -> %s\n", r.desktopPath.c_str(), entryExe.c_str());
        for (const auto& ip : r.iconPaths) std::printf("icon %s\n", ip.c_str());
        std::printf("byond:// links: registered in %s\nbyond:// links now open Fugue\n", r.mimeappsPath.c_str());
        return 0;
    }

    std::string err;
    auto loaded = account::loadConfig(&err);
    if (!loaded) {
        std::fprintf(stderr, "pager: config: %s\n", err.c_str());
        if (!linked) return 1;
    }
    account::Config noConfig;
    noConfig.servers = account::defaultServers();
    const std::string hubAddr = o.hubAddr.empty() ? pager::kHubLinkAddr : o.hubAddr;
    if (o.login || o.logout)
        return pager::runAccountCommand(
            {o.ss14 ? pager::AccountKind::Ss14 : pager::AccountKind::Byond,
             o.logout,
             o.account,
             {o.keytxt.empty() ? loaded->keytxt : o.keytxt, hubAddr, pager::openDreamHelper(self)}},
            *loaded, readPassword);
    account::Config cfg = loaded.value_or(noConfig);
    std::string savedAccount = cfg.account;
    if (o.haveAccount) cfg.account = o.account;  // this run only: the saved one is put back before any write
    if (!o.keytxt.empty()) cfg.keytxt = o.keytxt;
    pager::CheckOptions copt;
    copt.selfIsClient = true;
    copt.selfExe = self;

    if (o.list) {
        std::string s = pager::renderList(cfg, pager::check(cfg, copt));
        std::fwrite(s.data(), 1, s.size(), stdout);
        return 0;
    }
    Click click;
    int rc = 0;
    // To a launcher that has been opened since, or at the same moment.
    const auto handOver = [&] {
        if (click.game) return running.report(QString::fromStdString(click.addr), *click.game);
        return running.forward(QString::fromStdString(o.join));
    };
    if (!o.join.empty()) {
        rc = loaded ? joinHeadless(o, *loaded, cfg, copt, linked ? &click : nullptr) : 1;
        if (!linked || !(click.ask || click.game || !click.problem.empty() || !loaded)) return rc;
        if (handOver()) return click.game ? rc : 0;
        if (QString display; !pager::displayAnswers(&display)) {
            std::fprintf(stderr, "pager: no window for this: the display %s does not answer\n", qPrintable(display));
            return rc;
        }
        if (click.game) loaded = account::loadConfig(&err);  // the player can have changed it during the game
        cfg = loaded.value_or(noConfig);
        savedAccount = cfg.account;
        makeApp(true);
    }

    // ---- the window ----
    pager::PagerWindow win;
    std::string persistedAccount = savedAccount;  // what pager.json says; an -account override is this run only
    auto persist = [&] {
        if (!loaded)
            return win.appendLog("[pager] not saved, since pager.json could not be read");  // it stays as it is
        account::Config p = cfg;
        p.account = persistedAccount;
        if (!o.keytxt.empty()) p.keytxt = loaded->keytxt;
        std::string se;
        if (!account::saveConfig(p, &se))
            win.appendLog("[pager] could not save the server list: " + QString::fromStdString(se));
    };
    auto refresh = [&] { win.setState(cfg, pager::check(cfg, copt)); };
    // After a remembered "Play as guest" the window opens on the server list rather than Sign in.
    if (pager::choiceAtStart(cfg.account, o.haveAccount, pager::guestRemembered(), true).guest)
        win.setGuestChosen(true);
    win.setAutoSignIn(pager::autoSignIn());
    refresh();
    QProcess* child = nullptr;
    auto stopChild = [&] {
        if (child && child->state() != QProcess::NotRunning) {
#ifdef _WIN32
            child->terminate();
#else
            ::kill(pid_t(child->processId()), SIGINT);  // a clean disconnect lets the same account straight back in
#endif
            if (!child->waitForFinished(4000)) child->kill();
        }
    };
    // Warm-up process (Download resources). Stopping it loses nothing: each file is stored by temp+rename once verified,
    // so a later pass resumes where this one stopped.
    QProcess* warmer = nullptr;
    bool warmCancelled = false;
    auto stopWarmer = [&] {
        if (warmer && warmer->state() != QProcess::NotRunning) {
            warmCancelled = true;
#ifdef _WIN32
            warmer->terminate();
#else
            ::kill(pid_t(warmer->processId()), SIGINT);
#endif
            if (!warmer->waitForFinished(3000)) warmer->kill();
        }
    };
    // Signing in and out, for both accounts, and the join that waits for one.
    pager::AccountControl accounts(
        win, cfg, {cfg.keytxt, hubAddr, pager::openDreamHelper(self)}, [&] { return pager::check(cfg, copt); },
        [&] {
            persistedAccount = cfg.account;
            persist();
        },
        refresh);
    // Says how a game joined to srv has ended, and asks for the account if it was for want of one.
    const auto gameOver = [&](const account::Server& srv, const pager::GameEnd& end) {
        refresh();  // the game can have found out that the sign-in has ended
        const std::string why = pager::isOpenDream(srv.addr) ? pager::openDreamError(end.said) : std::string();
        if (end.code == 0)
            win.setStatus("The game closed.");
        else if (end.code == pager::GameEnd::kNotStarted)
            win.setStatus(kNotStarted, true);
        else if (win.setStatus({}); accounts.gameEnded(pager::check(cfg, copt), srv, end))
            return;
        else if (!why.empty())
            win.setStatus(QString::fromStdString(why), true);
        // A world that bans guests closes the connection silently, so name that as a likely cause.
        else if (end.guest && srv.hub)
            win.setAccountStatus(
                "The game closed unexpectedly. If this server doesn't allow guests, sign in to play here.");
        else
            win.setStatus("The game closed unexpectedly. Open Details to see why.", true);
    };
    QObject::connect(
        &win, &pager::PagerWindow::joinRequested, &win, [&](const QString& qaddr, bool hub, const QString&) {
            account::Server srv = resolveTarget(cfg, qaddr.toStdString(), hub);
            pager::Status s2 = pager::check(cfg, copt);
            if (accounts.holdJoin(s2, srv)) return;
            if (auto b = pager::blocker(s2, srv)) {
                win.appendLog("pager: " + QString::fromStdString(*b));
                win.setStatus(QString::fromStdString(pager::plainBlocker(s2, srv).value_or(*b)), true);
                return;
            }
            accounts.joinStarts();
            // Joining stops any download: the game's own connection fetches the rest, and two connections would share one link.
            stopWarmer();
            std::vector<std::string> cmd;
            std::string e2;
            if (!pager::buildCommand(cfg, srv, self, o.pass, &cmd, &e2)) {
                win.appendLog("pager: " + QString::fromStdString(e2));
                win.setStatus(kNotStarted, true);
                return;
            }
            cfg.remember(srv);
            persist();
            delete child;
            child = new QProcess(&win);
            child->setProcessChannelMode(QProcess::MergedChannels);
            child->setProcessEnvironment(pager::childEnvironment(pager::accountFor(srv.addr)));
            const bool guest = pager::joinsAsGuest(s2, srv);
            auto said = std::make_shared<std::string>();  // GameEnd::said
            QObject::connect(child, &QProcess::readyRead, &win, [&win, said, c = child] {
                const QByteArray b = c->readAll();
                pager::keepTail(*said, b);
                win.appendLog(QString::fromUtf8(b));
            });
            QObject::connect(child, &QProcess::started, &win, [&win, c = child] {
                win.appendLog(QString("[pager] client pid %1").arg(qint64(c->processId())));
                win.setClientRunning(true);
            });
            QObject::connect(child, &QProcess::errorOccurred, &win, [&win, c = child](QProcess::ProcessError) {
                if (c->state() == QProcess::NotRunning) {
                    win.appendLog("[pager] could not start the client: " + c->errorString());
                    win.setClientRunning(false);
                    win.setStatus(kNotStarted, true);
                }
            });
            QObject::connect(child, &QProcess::finished, &win,
                             [&, said, srv, c = child, guest](int code, QProcess::ExitStatus es) {
                                 const QByteArray rest = c->readAll();
                                 pager::keepTail(*said, rest);
                                 win.appendLog(QString::fromUtf8(rest));
                                 win.appendLog(QString("[pager] client exited (%1)").arg(code));
                                 win.setClientRunning(false);
                                 const bool crashed = es != QProcess::NormalExit;
                                 gameOver(srv, {crashed ? pager::GameEnd::kCrashed : code, false, *said, guest});
                             });
            QStringList qargs;
            for (size_t i = 1; i < cmd.size(); i++) qargs << QString::fromStdString(cmd[i]);
            win.appendLog("[pager] " + QString::fromStdString(pager::displayCommand(cmd)));
            win.setStatus("Starting the game\xe2\x80\xa6");
            child->start(QString::fromStdString(cmd[0]), qargs);
        });
    // Download resources: the client's headless --prefetch pass for one saved server, with progress on the game tab.
    // One at a time, never while a game runs; Cancel or Join stops it.
    QObject::connect(
        &win, &pager::PagerWindow::warmRequested, &win, [&](const QString& qaddr, bool hub, const QString&) {
            if (warmer && warmer->state() != QProcess::NotRunning) return;
            warmCancelled = false;
            account::Server srv = resolveTarget(cfg, qaddr.toStdString(), hub);
            pager::Status s2 = pager::check(cfg, copt);
            if (auto b = pager::blocker(s2, srv)) {
                win.setStatus(QString::fromStdString(pager::plainBlocker(s2, srv).value_or(*b)), true);
                return;
            }
            std::vector<std::string> pass = o.pass, cmd;
            pass.push_back("--prefetch");
            std::string e2;
            if (!pager::buildCommand(cfg, srv, self, pass, &cmd, &e2)) {
                win.appendLog("pager: " + QString::fromStdString(e2));
                win.setStatus("Could not start the download. Open Details to see why.", true);
                return;
            }
            delete warmer;
            warmer = new QProcess(&win);
            warmer->setProcessChannelMode(QProcess::MergedChannels);
            warmer->setProcessEnvironment(pager::childEnvironment(pager::accountFor(srv.addr)));
            auto buf = std::make_shared<std::string>();
            auto last = std::make_shared<pager::WarmProgress>();
            auto feed = [&win, buf, last](const QByteArray& b) {
                win.appendLog(QString::fromUtf8(b));
                buf->append(b.constData(), size_t(b.size()));
                size_t nl;
                while ((nl = buf->find('\n')) != std::string::npos) {
                    std::string line = buf->substr(0, nl);
                    buf->erase(0, nl + 1);
                    pager::WarmProgress wp;
                    if (!pager::parseWarmLine(line, wp)) continue;
                    *last = wp;
                    if (!wp.summary) win.setWarming(true, QString::fromStdString(pager::plainWarmProgress(wp)));
                }
            };
            QObject::connect(warmer, &QProcess::readyRead, &win, [feed, c = warmer] { feed(c->readAll()); });
            QObject::connect(warmer, &QProcess::errorOccurred, &win, [&win, c = warmer](QProcess::ProcessError) {
                if (c->state() == QProcess::NotRunning) {
                    win.appendLog("[pager] could not start the download: " + c->errorString());
                    win.setWarming(false, "Could not start the download. Open Details to see why.", true);
                }
            });
            QObject::connect(
                warmer, &QProcess::finished, &win, [&, feed, last, srv, c = warmer](int code, QProcess::ExitStatus es) {
                    feed(c->readAll() + "\n");
                    win.appendLog(QString("[pager] download exited (%1)").arg(code));
                    const bool ok = code == 0 && es == QProcess::NormalExit && last->summary && last->ok;
                    if (ok) {
                        cfg.markPrefetched(srv);
                        persist();
                        refresh();
                    }
                    QString msg = last->summary ? QString::fromStdString(pager::plainWarmProgress(*last))
                                  : warmCancelled
                                      ? QString(
                                            "Download stopped. What arrived is kept; Download resources picks up where "
                                            "it stopped.")
                                      : QString("The download stopped unexpectedly. Open Details to see why.");
                    if (warmCancelled && !ok) {
                        win.setWarming(false, msg);
                        return;
                    }
                    win.setWarming(false, msg, !ok);
                });
            QStringList qargs;
            for (size_t i = 1; i < cmd.size(); i++) qargs << QString::fromStdString(cmd[i]);
            win.appendLog("[pager] " + QString::fromStdString(pager::displayCommand(cmd)));
            win.setWarming(true, "Connecting to download resources\xe2\x80\xa6");
            warmer->start(QString::fromStdString(cmd[0]), qargs);
        });
    QObject::connect(&win, &pager::PagerWindow::warmCancelRequested, &win, [&] { stopWarmer(); });
    // What goes is in pager/cache.h; pager.json stays. Refused while a client runs.
    QObject::connect(&win, &pager::PagerWindow::clearCacheRequested, &win, [&] {
        if (!child || child->state() == QProcess::NotRunning) accounts.clearCache();
    });
    QObject::connect(&win, &pager::PagerWindow::serverAdded, &win, [&](const QString& qaddr) {
        // remember() stamps LastPlayed; an added server has not been played, so clear that stamp.
        std::string addr = qaddr.toStdString();
        bool existed = cfg.find(addr) >= 0;
        account::Server s;
        s.name = s.addr = addr;
        if (existed) s = cfg.servers[size_t(cfg.find(addr))];
        cfg.remember(s);
        if (int i = cfg.find(addr); i >= 0 && !existed) cfg.servers[size_t(i)].lastPlayed = account::Timestamp{};
        persist();
        refresh();
    });
    QObject::connect(&win, &pager::PagerWindow::serverRemoved, &win, [&](const QString& qaddr) {
        cfg.remove(qaddr.toStdString());
        persist();
        refresh();
    });
    // The pager quits on Exit or on closing it with no game running; a window hidden to the tray is not a last window closed.
    QApplication::setQuitOnLastWindowClosed(false);
    QObject::connect(&win, &pager::PagerWindow::quitRequested, app.get(), &QCoreApplication::quit);
    QObject::connect(app.get(), &QCoreApplication::aboutToQuit, &win, stopChild);
    QObject::connect(app.get(), &QCoreApplication::aboutToQuit, &accounts, &pager::AccountControl::leaving);
    QObject::connect(app.get(), &QCoreApplication::aboutToQuit, &win,
                     stopWarmer);  // a download in progress keeps what arrived
    const auto refuseLink = [&](const std::string& why, const std::string& plain) {
        win.appendLog("pager: " + QString::fromStdString(why));
        win.setStatus(QString::fromStdString(plain), true);
    };
    const auto playing = [&] { return child && child->state() != QProcess::NotRunning; };
    // A link opened while the pager runs joins like the Join button, and like it is refused while a game runs.
    auto openLink = [&](const std::string& link) {
        win.showPager();
        if (playing()) {
            win.setStatus("Close the game before joining another server.", true);
            return;
        }
        std::string error;
        auto addr = pager::parseServer(link, &error);
        if (!addr) return refuseLink(error, plainLinkError(error));
        emit win.joinRequested(QString::fromStdString(*addr), false, QString());
    };
    // A game that a clicked link started without this window is over.
    const auto linkedGameOver = [&](const std::string& addr, const pager::GameEnd& end) {
        win.appendLog(QString::fromStdString(end.said));
        if (end.code == pager::GameEnd::kCrashed)
            win.appendLog("[pager] client crashed");
        else if (end.code != pager::GameEnd::kNotStarted)
            win.appendLog(QString("[pager] client exited (%1)").arg(end.code));
        const account::Server srv = resolveTarget(cfg, addr, false);
        if (!playing()) return gameOver(srv, end);
        win.setStatus("The game from the link you clicked closed unexpectedly. Open Details to see why.", true);
    };
#ifdef Q_OS_MACOS
    fugue::shell::UrlOpener urlOpener(
        &win, [&](const QUrl& url) { openLink(url.toString(QUrl::FullyEncoded).toStdString()); });
#endif
    // What an OpenDream server says of itself, for its page.
    pager::ServerAsker asker(pager::openDreamHelper(self));
    QObject::connect(&win, &pager::PagerWindow::serverOpened, &asker, &pager::ServerAsker::ask);
    QObject::connect(&asker, &pager::ServerAsker::asking, &win, &pager::PagerWindow::setServerAsking);
    QObject::connect(&asker, &pager::ServerAsker::answered, &win, &pager::PagerWindow::setServerInfo);
    pager::InstanceServer instance([&](const QString& link) {
        if (link.isEmpty())
            win.showPager();
        else
            openLink(link.toStdString());
    });
    instance.onGameEnded([&](const QString& link, const pager::GameEnd& end) {
        win.showPager();
        if (const auto addr = pager::parseServer(link.toStdString())) linkedGameOver(*addr, end);
    });
    if (!instance.listen(pager::instanceName()) && o.plain) {
        if (handOver()) return click.game ? rc : 0;
        instance.listen(pager::instanceName());
    }
    win.show();
    QTimer::singleShot(0, &win, [&] {
        win.askAtStart(o.haveAccount, linked);
        if (!linked) return;
        if (click.game)
            linkedGameOver(click.addr, *click.game);
        else if (!loaded)
            refuseLink("config: " + err,
                       "Fugue could not read its settings, so your servers are not shown and changes are not kept. "
                       "Open Details to see why.");
        else if (!click.problem.empty())
            refuseLink(click.detail, click.problem);
        else
            openLink(click.addr);
    });
    if (!kRelease) {  // dev-only hooks, compiled out of FUGUE_RELEASE
        if (!o.autoJoin.empty()) {
            QTimer::singleShot(300, &win, [&] {
                std::string terr;
                auto a = pager::parseServer(o.autoJoin, &terr);
                emit win.joinRequested(QString::fromStdString(a ? *a : o.autoJoin), false, QString());
            });
        }
        if (o.quitAfter >= 0)
            QTimer::singleShot(int(o.quitAfter * 1000), &win, [&] {
                stopChild();
                std::printf("LOGPANE-BEGIN\n%s\nLOGPANE-END\n", win.logText().toUtf8().constData());
                std::fflush(stdout);
                QCoreApplication::quit();
            });
    }
    return app->exec();
}

// `fugue-qt opendream ...`, always a process of its own: the launcher starts it (pager/opendream.h).
int openDreamMode(std::vector<std::string>& args) {
#ifdef FUGUE_HAVE_OPENDREAM
    if (kRelease) closeOwnMemory();  // it holds an SS14 account's token, and its password while signing in
    std::string name = "fugue-qt opendream";
    std::vector<char*> argv{name.data()};
    for (auto& s : args) argv.push_back(s.data());
    argv.push_back(nullptr);
    return openDreamMain(int(argv.size()) - 1, argv.data());
#else
    (void)args;
    std::fprintf(stderr, "This Fugue was built without support for OpenDream servers.\n");
    return 1;
#endif
}
}  // namespace

int main(int argc, char** argv) {
#ifdef Q_OS_LINUX
    if (qgetenv("FUGUE_GPU_PROBE") == "1") return fugue::shell::gpuProbeChild(argc, argv);
#endif
    // Mode selection: pager/dsargv.h chooseMode. Installed as dreamseeker (a symlink or copy, any case), the whole
    // command line is DreamSeeker's, so the mode is the client even in a release build.
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) args.push_back(argv[i]);
    fugue::pager::Mode m = fugue::pager::chooseMode(argc > 0 ? argv[0] : "", args, kRelease);
    const std::string& mode = m.mode;
    std::vector<std::string>& rest = m.rest;
    if (mode == "opendream") return openDreamMode(rest);  // it draws nothing: no graphics backend, no Qt object
    // Before anything of Qt's reads the environment (shell/gpubackend.h).
#ifdef Q_OS_MACOS
    fugue::shell::settleGpuBackend(&fugue::shell::metalAvailable);
#elif !defined(Q_OS_LINUX)
    fugue::shell::settleGpuBackend();
#endif
#ifdef Q_OS_MACOS
    // BYOND's CTRL macros refer to the physical Control key, not Command.
    QCoreApplication::setAttribute(Qt::AA_MacDontSwapCtrlAndMeta);
#endif
#ifdef Q_OS_LINUX
    // Only the client draws a map, so only it pays for probing which backend can (a child process per candidate).
    if (mode == "client")
        fugue::shell::settleGpuBackend(nullptr, &fugue::shell::gpuBackendWorks);
    else
        fugue::shell::settleGpuBackend();
#endif
    if (mode == "version") {
        std::printf("%s\n", kRelease ? kVersionRelease : kVersionDev);
        return 0;
    }
    // The launcher asks first, so that a player does not meet this only at the first join.
    const bool launcherWindow = mode == "pager" && pagerOpensWindow(rest);
    if ((launcherWindow || mode == "client" || mode == "webcheck") && !fugue::webSandboxWorks())
        return fugue::webSandboxRefused(argc, argv, mode != "webcheck" && fugue::pager::displayNamed());
    if (mode == "pager") return pagerMain(argc, argv, rest);
    if (mode == "webcheck") return webcheckMain(argc, argv);
    // client: hand clientMain an argv with the subcommand removed
    std::vector<char*> cargv{argv[0]};
    for (auto& s : rest) cargv.push_back(s.data());
    cargv.push_back(nullptr);
    return clientMain(int(cargv.size()) - 1, cargv.data());
}
