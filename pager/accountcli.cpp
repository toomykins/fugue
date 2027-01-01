#include "pager/accountcli.h"
#include <cstdio>
#include "account/records.h"
#include "fugue_env.h"

namespace fugue::pager {
namespace {

void wipe(std::string& s) {
    volatile char* p = s.data();
    for (size_t i = 0; i < s.size(); i++) p[i] = 0;
    s.clear();
}

std::string secret(const char* variable, const std::string& question, const Prompt& prompt) {
    std::string s = fugueEnvOr(variable);
    if (s.empty()) s = prompt(question);
    return s;
}

int login(const AccountCommand& c, account::Config& cfg, const Prompt& prompt) {
    const AccountType& type = accountType(c.kind);
    const bool byond = c.kind == AccountKind::Byond;
    const std::string name = c.account.empty() ? type.status(cfg).name : c.account;
    if (name.empty()) {
        std::fprintf(stderr, "pager: no account set -- run with -account <%s>\n",
                     byond ? "YourBYONDKey" : "YourSS14Name");
        return 1;
    }
    const std::string of = std::string(type.name) + " password for " + name;
    std::string password =
        secret(byond ? "BYOND_PASSWORD" : "SS14_PASSWORD", of + " (used once to sign in, stored nowhere): ", prompt);
    if (!byond && password.empty()) {
        std::fprintf(stderr, "pager: no password given\n");
        return 1;
    }
    AccountResult r = type.signIn(c.tools, name, password, {});
    if (r.needsCode) {
        std::string code = secret("SS14_CODE", "Two-factor code: ", prompt);
        if (!code.empty()) r = type.signIn(c.tools, name, password, code);
        wipe(code);
    }
    wipe(password);
    if (!r.ok) {
        const std::string detail = r.detail.empty() || r.detail == r.error ? "" : " (" + r.detail + ")";
        std::fprintf(stderr, "pager: %s%s\n", r.error.c_str(), detail.c_str());
        return 1;
    }
    if (!r.warning.empty()) std::fprintf(stderr, "pager: warning: %s\n", r.warning.c_str());
    if (!byond) {
        std::printf("Space Station 14: %s.\n", describeAccount(type.status(cfg)).c_str());
        return 0;
    }
    type.setSaved(cfg, r.name);
    if (std::string e; !account::saveConfig(cfg, &e))
        std::fprintf(stderr, "pager: warning: could not save the account name: %s\n", e.c_str());
    std::printf("wrote %s's key block to %s (0600). You can play as %s now.\n", r.name.c_str(), r.savedTo.c_str(),
                r.name.c_str());
    return 0;
}

int logout(const AccountCommand& c, account::Config& cfg) {
    const AccountType& type = accountType(c.kind);
    const AccountStatus was = type.status(cfg);
    if (!c.account.empty() && account::ckey(c.account) != account::ckey(was.name)) {
        std::fprintf(stderr, "pager: %s is not signed in to %s\n", c.account.c_str(), type.name);
        return 1;
    }
    const AccountResult r = type.signOut(c.tools);
    if (!cfg.account.empty() && c.kind == AccountKind::Byond) {
        type.setSaved(cfg, "");
        if (std::string e; !account::saveConfig(cfg, &e)) {
            std::fprintf(stderr, "pager: could not save the server list: %s\n", e.c_str());
            return 1;
        }
    }
    if (!r.detail.empty()) std::fprintf(stderr, "pager: warning: %s\n", r.detail.c_str());
    if (const std::string e = signOutProblem(was, type.status(cfg), r); !e.empty()) {
        std::fprintf(stderr, "pager: %s\n", e.c_str());
        return 1;
    }
    if (was.name.empty())
        std::printf("Nobody was signed in to %s.\n", type.name);
    else
        std::printf("Signed out of %s: %s.%s\n", type.name, was.name.c_str(),
                    c.kind == AccountKind::Byond ? " Its saved sign-in stays on this computer." : "");
    return 0;
}

}  // namespace

int runAccountCommand(const AccountCommand& c, account::Config cfg, const Prompt& prompt) {
    if (!accountType(c.kind).available(c.tools) && !c.logout) {
        std::fprintf(stderr, "pager: OpenDream servers: this Fugue was built without support for them\n");
        return 1;
    }
    return c.logout ? logout(c, cfg) : login(c, cfg, prompt);
}

}  // namespace fugue::pager
