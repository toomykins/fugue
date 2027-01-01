#include "pager/accounts.h"
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <algorithm>
#include <utility>
#include "fugue_env.h"
#include "pager/hublink.h"
#include "pager/launch.h"
#include "pager/opendream.h"
#include "pager/signin.h"
#include "pager/text.h"

namespace fugue::pager {
namespace {

std::string dayOrUnknown(const std::optional<account::Timestamp>& until) {
    return until ? accountDay(*until) : "it runs out";
}

class Byond final : public AccountType {
public:
    Byond()
        : AccountType(AccountKind::Byond, "BYOND", "pager-guest", "https://secure.byond.com/Join",
                      "https://www.byond.com/members/?command=forgot_password",
                      "You only sign in once on each computer.", false) {}

    AccountStatus status(const account::Config& cfg) const override {
        AccountStatus s{kind, AccountState::None, cfg.account, {}};
        if (cfg.account.empty())
            s.state = guestRemembered(kind) ? AccountState::Guest : AccountState::None;
        else
            s.state = account::loadAccount(cfg.account) ? AccountState::SignedIn : AccountState::Ended;
        return s;
    }
    AccountResult signIn(const AccountTools& t, const std::string& name, const std::string& password,
                         const std::string&) const override {
        const SignInResult r =
            pager::signIn(name, password, t.keytxt, t.hubAddr.empty() ? std::string(kHubLinkAddr) : t.hubAddr);
        AccountResult out{r.ok, r.account, r.keyTxtPath, plainSignInMessage(r.failure), r.detail};
        if (std::string e; r.ok && !rememberGuest(false, &e, kind)) out.detail += "; the guest choice stays: " + e;
        return out;
    }
    // The identity stays on this computer, so that the next sign-in needs no password; only Clear cache removes it.
    AccountResult signOut(const AccountTools&) const override {
        AccountResult out;
        out.ok = true;
        if (std::string e; !rememberGuest(false, &e, kind)) out.detail = "the guest choice stays: " + e;
        return out;
    }
    bool setSaved(account::Config& cfg, const std::string& name) const override {
        cfg.account = name;
        return true;
    }
    bool playAsGuest(account::Config& cfg, std::string* err) const override {
        cfg.account.clear();
        return rememberGuest(true, err, kind);
    }
};

// The day until which the account that a sign-in has replaced stays valid, if it was not signed out (kOpenDreamOldAccount).
std::optional<std::string> oldAccountUntil(const std::string& said) {
    const size_t at = said.starts_with(kOpenDreamOldAccount) ? 0 : said.find(std::string("\n") + kOpenDreamOldAccount);
    if (at == std::string::npos) return {};
    const size_t from = said.find(kOpenDreamOldAccount, at) + std::string_view(kOpenDreamOldAccount).size();
    return dayOrUnknown(account::parseRfc3339(trimSpace(said.substr(from, said.find('\n', from) - from))));
}

QByteArray contents(const QString& file) {
    QFile f(file);
    return f.open(QIODevice::ReadOnly) ? f.read(1 << 18) : QByteArray();
}
QByteArray tokenIn(const QString& ss14Account) { return contents(ss14Account).split('\n').value(4); }

class Ss14 final : public AccountType {
public:
    Ss14()
        : AccountType(AccountKind::Ss14, "Space Station 14", "pager-guest-ss14",
                      "https://account.spacestation14.com/Identity/Account/Register",
                      "https://account.spacestation14.com/Identity/Account/ForgotPassword",
                      "ss14:// servers use it. It is not your BYOND account.", true) {}

    bool available(const AccountTools& t) const override { return !t.helper.empty(); }

    AccountStatus status(const account::Config&) const override {
        AccountStatus s{kind, AccountState::None, {}, {}};
        // The service, the name, the id, the end and the token, a line each. Half a file is no account.
        QFile f(QString::fromStdString(ss14AccountPath()));
        std::vector<std::string> line;
        if (f.open(QIODevice::ReadOnly))
            for (int i = 0; i < 5; i++) line.push_back(f.readLine(1 << 16).trimmed().toStdString());
        if (line.size() == 5 && !line[1].empty() && !line[4].empty()) {
            s.name = line[1];
            s.until = account::parseRfc3339(line[3]);
            // An end that cannot be read is left to the service, which is asked at the next join.
            s.state =
                s.until && s.until->sec <= account::Timestamp::now().sec ? AccountState::Ended : AccountState::SignedIn;
        }
        if (s.state != AccountState::SignedIn && guestRemembered(kind)) s = {kind, AccountState::Guest, {}, s.until};
        s.handedOver = ss14HandedOver();
        return s;
    }

    AccountResult signIn(const AccountTools& t, const std::string& name, const std::string& password,
                         const std::string& code) const override {
        AccountResult out;
        const std::vector<std::string> program = openDreamProgram(openDreamCommand(t.helper, {}, {}));
        QStringList args;
        for (size_t i = 1; i < program.size(); i++) args << QString::fromStdString(program[i]);
        args << QStringList{"sign-in", "--files", QString::fromStdString(openDreamDir()), "--user",
                            QString::fromStdString(name)};
        // Authenticator programs show a code in groups.
        const QString digits = QString::fromStdString(code).remove(QRegularExpression("\\s"));
        if (!digits.isEmpty()) args << "--code" << "-";
        if (const std::string s = fugueEnvOr("SS14_AUTH"); !s.empty())
            args << "--account-service" << QString::fromStdString(s);
        QProcess p;
        p.setProcessChannelMode(QProcess::MergedChannels);
        p.setProcessEnvironment(childEnvironment(kind));
        p.start(QString::fromStdString(program[0]), args);
        if (!p.waitForStarted(5000)) {
            out.error = "Could not start Fugue's OpenDream program.";
            return out;
        }
        // On its standard input, since everybody on this computer can read a command line.
        std::string lines = password + "\n" + digits.toStdString() + "\n";
        p.write(lines.data(), qint64(lines.size()));
        std::ranges::fill(lines, '\0');
        p.closeWriteChannel();
        if (!p.waitForFinished(kAccountWaitMs)) {
            p.kill();
            p.waitForFinished(1000);
            out.error = "The account service does not answer.";
            return out;
        }
        const std::string said = p.readAll().toStdString();
        const int exit = p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
        out.detail = openDreamError(said);
        if (exit == 0) {
            out.name = ss14AccountName();
            out.savedTo = ss14AccountPath();
            out.ok = !out.name.empty();
            if (!out.ok) out.error = "Could not save your sign-in on this computer.";
            if (const auto until = oldAccountUntil(said))
                out.warning =
                    "You are signed in, but the account service could not be told that your old sign-in is over: " +
                    std::exchange(out.detail, {}) + " The old one stays valid there until " + *until + ".";
            if (std::string e; out.ok && !rememberGuest(false, &e, kind))
                out.detail += "; the guest choice stays: " + e;
        } else if (exit == kOpenDreamNeedsCode || exit == kOpenDreamWrongCode) {
            out.needsCode = true;
            out.error = exit == kOpenDreamNeedsCode ? "This account needs a two-factor code."
                                                    : "That two-factor code is wrong or too old.";
        } else
            out.error = out.detail.empty() ? "That did not work." : out.detail;
        return out;
    }

    AccountResult signOut(const AccountTools& t) const override {
        AccountResult out;
        const QString file = QString::fromStdString(ss14AccountPath()), half = file + ".new";
        if (std::string e; !rememberGuest(false, &e, kind)) out.detail = "the guest choice stays: " + e;
        if (!QFile::exists(file) && !QFile::exists(half)) {
            out.ok = true;
            return out;
        }
        const QByteArray token = tokenIn(file), halfWas = contents(half);
        out.error = t.helper.empty() ? "Fugue's OpenDream program is not installed." : ss14SignOut(t.helper);
        out.ok = out.error.empty();
        // What the program did not get to. Somebody can have signed in meanwhile, in a terminal: that account stays.
        for (const QString& f : {file, half})
            if (QFile::exists(f) && (f == file ? tokenIn(f) == token : contents(f) == halfWas) && !QFile::remove(f)) {
                out.ok = false;
                out.error = "Could not remove " + f.toStdString() + ".";
            }
        return out;
    }

    // A join uses a saved account that has not ended, so a guest is somebody who has none.
    bool playAsGuest(account::Config& cfg, std::string* err) const override {
        const AccountStatus s = status(cfg);
        if (s.state == AccountState::SignedIn) {
            if (err) *err = "sign out of " + s.name + " first";
            return false;
        }
        QFile file(QString::fromStdString(ss14AccountPath()));
        if (file.exists() && !file.remove()) {
            if (err) *err = "remove " + file.fileName().toStdString() + ": " + file.errorString().toStdString();
            return false;
        }
        return rememberGuest(true, err, kind);
    }
};

}  // namespace

AccountKind accountFor(std::string_view addr) { return isOpenDream(addr) ? AccountKind::Ss14 : AccountKind::Byond; }

const std::vector<const AccountType*>& accountTypes() {
    static const Byond byond;
    static const Ss14 ss14;
    static const std::vector<const AccountType*> all{&byond, &ss14};
    return all;
}

const AccountType& accountType(AccountKind kind) {
    return **std::ranges::find(accountTypes(), kind, &AccountType::kind);
}

std::string accountDay(const account::Timestamp& t) { return account::formatRfc3339(t).substr(0, 10); }

std::string describeAccount(const AccountStatus& s) {
    switch (s.state) {
        case AccountState::None: return "not signed in";
        case AccountState::Guest: return "(guest)";
        case AccountState::SignedIn: return s.name + ", signed in" + (s.until ? " until " + accountDay(*s.until) : "");
        case AccountState::Ended:
            return s.name + ", the sign-in has ended" + (s.until ? " on " + accountDay(*s.until) : "");
    }
    return {};
}

std::string signOutProblem(const AccountStatus& was, const AccountStatus& is, const AccountResult& r) {
    if (r.ok) return {};
    if (!is.name.empty()) return r.error;  // it is still here
    if (was.until && was.until->sec <= account::Timestamp::now().sec) return {};
    return "Signed out on this computer, but the account service could not be told: " + r.error +
           " The sign-in stays valid there until " + dayOrUnknown(was.until) + ".";
}

bool ss14HandedOver() { return !qEnvironmentVariableIsEmpty("ROBUST_AUTH_TOKEN"); }

std::vector<std::string> openDreamProgram(std::vector<std::string> joinCommand) {
    joinCommand.erase(std::ranges::find(joinCommand, "--join"), joinCommand.end());
    return joinCommand;
}

}  // namespace fugue::pager
