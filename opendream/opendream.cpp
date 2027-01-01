#include "opendream.h"
#include "robust/json.h"
#include "robust/player.h"
#include "robust/server.h"
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <sys/file.h>
#include <sys/wait.h>
#include <termios.h>
#include <thread>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <unistd.h>

namespace {
volatile std::sig_atomic_t stop = 0;

// From standard input, so that it is in no list of processes. Not shown while it is typed.
std::string ask(const std::string& what) {
    termios was{};
    const bool typed = isatty(STDIN_FILENO) && !tcgetattr(STDIN_FILENO, &was);
    if (typed) {
        std::fprintf(stderr, "%s: ", what.c_str());
        termios quiet = was;
        quiet.c_lflag &= ~tcflag_t(ECHO);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
    }
    std::string line;
    std::getline(std::cin, line);
    if (typed) tcsetattr(STDIN_FILENO, TCSAFLUSH, &was), std::fputc('\n', stderr);
    return line;
}

// Held while the saved account is read and changed. Only the first of two renewals of a token counts, so that of two joins
// at once the second would otherwise take the sign-in for ended.
struct AccountLock {
    const int fd;
    explicit AccountLock(const std::string& file)
        : fd(open(std::filesystem::path(file).parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)) {
        if (fd >= 0) flock(fd, LOCK_EX);
    }
    ~AccountLock() {
        if (fd >= 0) close(fd);
    }
};

// Signs an account out while the launcher waits, so a slow service gets a few seconds only. "" when that worked, or why not;
// *late: the request still runs, and this process has to end with _Exit.
std::string revoke(const robust::Account& a, bool* late) {
    std::packaged_task<void()> task([a] { robust::signOut(a); });
    auto done = task.get_future();
    std::thread(std::move(task)).detach();
    *late = done.wait_for(std::chrono::seconds(8)) != std::future_status::ready;
    if (*late) return "the account service does not answer";
    try {
        done.get();
    } catch (const std::exception& e) { return e.what(); }
    return {};
}

// Signs out an account that a new sign-in, which is saved by now, has replaced.
void leaveOldAccount(const robust::Account& old) {
    bool late = false;
    const std::string why = revoke(old, &late);
    if (!why.empty())
        std::fprintf(stderr, "%s%s\nfugue_opendream: %s\n", kOpenDreamOldAccount, old.expires.c_str(), why.c_str());
    if (late) std::_Exit(0);
}

// A sign-in that could not be saved is of no use to anybody, so it ends at the service too. The exit code.
int leaveUnsaved(const robust::Account& a, const std::string& problem) {
    bool late = false;
    const std::string why = revoke(a, &late);
    std::fprintf(stderr, "fugue_opendream: %s\n",
                 why.empty() ? problem.c_str()
                             : (problem + ". The new sign-in stays valid at the account service until " +
                                a.expires.substr(0, 10) + ", as it could not be ended there: " + why)
                                   .c_str());
    if (late) std::_Exit(1);
    return 1;
}

bool handedOver() {
    const char* token = std::getenv("ROBUST_AUTH_TOKEN");
    return token && *token;
}

// The account the engine's own launcher passes on, or the one that signed in here. asGuest: not the latter.
// orGuest: a sign-in that has ended makes a guest too, rather than throw a SignInEnded.
robust::Account findAccount(const std::string& file, bool asGuest, bool orGuest) {
    robust::Account a;
    auto get = [](const char* name, std::string& to) {
        if (const char* v = std::getenv(name)) to = v;
    };
    get("ROBUST_AUTH_TOKEN", a.token);
    if (a) {
        get("ROBUST_AUTH_SERVER", a.service), get("ROBUST_AUTH_USERID", a.id);
        return a;
    }
    if (asGuest) return a;
    const AccountLock lock(file);
    a = robust::loadAccount(file);
    if (!a) return a;
    bool ended = false;
    try {
        const std::string had = a.token;
        ended = !robust::renew(a);
        if (a.token != had) robust::saveAccount(file, a);
    } catch (const std::exception& e) { std::fprintf(stderr, "Could not renew the SS14 sign-in: %s\n", e.what()); }
    if (!ended) return a;
    robust::endAccount(file, a.token);
    if (!orGuest) throw robust::SignInEnded();
    std::fprintf(stderr, "The SS14 sign-in of %s has ended; sign in again. Going on as a guest.\n", a.name.c_str());
    return {};
}

// A port that stays the same for a server, as Fugue keeps what it downloaded by the address it joined.
uint16_t portFor(const std::string& address) {
    uint32_t h = 2166136261u;
    for (unsigned char c : address) h = (h ^ c) * 16777619u;
    return uint16_t(20000 + h % 12000);
}

pid_t start(const std::vector<std::string>& command) {
    std::vector<char*> args;
    for (const std::string& a : command) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    const pid_t pid = fork();
    if (pid) return pid;
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGINT);
#endif
    for (int fd = 3; fd < 1024; fd++) close(fd);
    std::signal(SIGINT, SIG_DFL);
    std::signal(SIGTERM, SIG_DFL);
    for (const char* v : {"ROBUST_AUTH_TOKEN", "ROBUST_AUTH_SERVER", "ROBUST_AUTH_USERID"})
        unsetenv(v);  // not the game's
    execvp(args[0], args.data());
    std::fprintf(stderr, "cannot start %s\n", args[0]);
    _exit(127);
}

constexpr const char* kSignIn = "This server needs an SS14 account. Sign in first.";

// Runs the command with {address} in it filled in, and plays with it until it ends. Its exit code.
int playWith(robust::Player& player, std::vector<std::string> command) {
    for (std::string& a : command)
        if (a == "{address}") a = "127.0.0.1:" + std::to_string(player.port());
    const pid_t pid = start(command);
    if (pid < 0) throw std::runtime_error("cannot start the game");
    for (bool told = false;;) {
        int status = 0;
        if (waitpid(pid, &status, WNOHANG) == pid) {
            if (robust::announceRefused()) return kOpenDreamSignInEnded;
            if (player.needsAccount()) return std::fprintf(stderr, "%s\n", kSignIn), kOpenDreamNeedsAccount;
            const int exit = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
            return exit >= kOpenDreamNeedsAccount && exit <= kOpenDreamSignInEnded ? 1 : exit;
        }
        if ((stop || player.needsAccount() || robust::announceRefused()) && !told) kill(pid, SIGINT), told = true;
        player.step(5);
    }
}

}  // namespace

int openDreamMain(int argc, char** argv) try {
    robust::Options o;
    std::string address, user;
    std::vector<std::string> game;
    for (int i = 1; i < argc; i++) {
        if (std::string_view(argv[i]) != "--") continue;
        game.assign(argv + i + 1, argv + argc);
        argc = i;
    }
    const std::string command = argc > 1 && argv[1][0] != '-' ? argv[1] : "";
    std::string service = robust::Account{}.service, code, account;
    const std::map<std::string_view, std::function<void(const char*)>> options = {
        {"--join", [&](const char* v) { address = v; }},
        {"--address", [&](const char* v) { address = v; }},  // of info
        {"--libraries", [&](const char* v) { o.libraries = v; }},
        {"--server", [&](const char* v) { o.host = v; }},
        {"--server-port", [&](const char* v) { o.port = std::atoi(v); }},
        {"--port", [&](const char* v) { o.listen = uint16_t(std::atoi(v)); }},
        {"--files", [&](const char* v) { o.store = v; }},
        {"--user", [&](const char* v) { user = v; }},
        {"--account-service", [&](const char* v) { service = v; }},
        {"--code", [&](const char* v) { code = v; }},
        {"--account", [&](const char* v) { account = v; }},
        {"--loss", [&](const char* v) { o.loss = std::atof(v); }},  // for tests: drops this share of packets
    };
    // A slip must not end in a default: signing in would then go to the real service.
    bool understood = true;
    for (int i = command.empty() ? 1 : 2; i < argc && understood; i += 2) {
        const auto option = options.find(argv[i]);
        understood = option != options.end() && i + 1 < argc && !std::string_view(argv[i + 1]).starts_with("--");
        if (understood) option->second(argv[i + 1]);
    }
    const std::string accountFile = o.store + "/ss14-account";
    // Who reads the output can be gone before the service has heard everything. Not when joining: a game would inherit it.
    if (command == "sign-in" || command == "sign-out") std::signal(SIGPIPE, SIG_IGN);
    if (understood && command == "sign-in" && !o.store.empty() && !user.empty()) {
        std::filesystem::create_directories(o.store);
        if (!service.ends_with('/')) service += '/';
        const std::string password = ask("Password of the SS14 account " + user);
        if (code == "-") code = ask("Two-factor code");
        const robust::Account a = robust::signIn(service, user, password, code);
        robust::Account old;
        try {
            const AccountLock lock(accountFile);
            old = robust::loadAccount(accountFile);
            robust::saveAccount(accountFile, a);
        } catch (const std::exception& e) { return leaveUnsaved(a, e.what()); }
        std::fprintf(stderr, "Signed in as %s\n", a.name.c_str());
        if (old && old.token != a.token && !robust::ended(old)) leaveOldAccount(old);
        return 0;
    }
    if (understood && command == "sign-out" && !o.store.empty()) {
        robust::Account a;
        {
            const AccountLock lock(accountFile);  // a renewal that runs would write the file again
            a = robust::loadAccount(accountFile);
            std::filesystem::remove(accountFile);
            std::filesystem::remove(accountFile + ".new");  // from a saveAccount that was cut short
        }
        if (a && !robust::ended(a)) robust::signOut(a);
        return 0;
    }
    if (understood && command == "info" && !address.empty()) {
        // Each at once, as whoever asked may not wait for the next.
        const auto line = [](const std::string& s) {
            std::printf("%s\n", robust::jsonQuoted(s).c_str());
            std::fflush(stdout);
        };
        line(robust::askAbout(address, "/status"));
        const std::string info = robust::askAbout(address, "/info");
        line(info);
        line(robust::unknownEngine(info));
        return 0;
    }
    if (!understood || !command.empty() || o.libraries.empty() == address.empty() || o.store.empty()) {
        const char* me = argc > 0 ? argv[0] : "fugue_opendream";
        std::fprintf(stderr,
                     "usage: %s --join ss14://<host>[:port] --files <folder> [--port n] [--user name] "
                     "[--account none] [-- <game> {address}]\n"
                     "       %s --libraries <folder> --files <folder> [--server host] [--server-port n] "
                     "[--port n] [--user name] [--account none]\n"
                     "       %s sign-in --files <folder> --user <SS14 name> [--code <second factor>|-]\n"
                     "       %s sign-out --files <folder>\n"
                     "       %s info --address ss14://<host>[:port]\n",
                     me, me, me, me, me);
        return 2;
    }
    o.account = findAccount(accountFile, account == "none", address.empty());
    if (!user.empty()) o.user = user;
    if (!address.empty()) {
        std::filesystem::create_directories(o.store);
        o.address = address, o.libraries = o.store + "/libraries";
        const robust::ServerInfo server = robust::askServer(o.address, o.libraries);
        o.host = server.host, o.port = server.port, o.engine = server.engine, o.library = server.library;
        if (server.needsAccount && !o.account) {
            std::fprintf(stderr, "%s\n", kSignIn);
            return kOpenDreamNeedsAccount;
        }
    }
    std::signal(SIGINT, [](int) { stop = 1; });
    std::signal(SIGTERM, [](int) { stop = 1; });
    const bool anyPort = !o.listen && !address.empty();
    if (anyPort) o.listen = portFor(address);
    std::unique_ptr<robust::Player> made;
    try {
        made = std::make_unique<robust::Player>(o);
    } catch (const std::exception&) {
        if (!anyPort) throw;
        o.listen = 0;  // taken, perhaps by another Fugue on the same server
        made = std::make_unique<robust::Player>(o);
    }
    robust::Player& player = *made;
    std::fprintf(stderr, "Fugue may join 127.0.0.1:%d\n", player.port());
    if (!game.empty()) {
        const int exit = playWith(player, std::move(game));
        if (exit != kOpenDreamSignInEnded) return exit;
        const AccountLock lock(accountFile);
        const bool replaced = !robust::endAccount(accountFile, o.account.token);
        throw robust::SignInEnded(replaced && !handedOver());
    }
    while (!stop) player.step(5);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "fugue_opendream: %s\n", e.what());  // the pager shows this line
    if (const auto* c = dynamic_cast<const robust::CodeRefused*>(&e))
        return c->wrong ? kOpenDreamWrongCode : kOpenDreamNeedsCode;
    return dynamic_cast<const robust::SignInEnded*>(&e) ? kOpenDreamSignInEnded : 1;
}
