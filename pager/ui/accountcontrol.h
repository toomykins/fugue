// The launcher's side of the accounts: runs what the window asks for (signing in and out, playing as a guest) on every kind
// of account alike, and keeps the join that waits for one.
// Signing in and out go to another thread. The settings are read and written on this one only.
// A join goes by the accounts as the files have them at that moment, not by what the window last showed. One that needs an
// account waits while the Sign in window is open for it: a sign-in to that kind of account, or the choice to play as a
// guest, goes on with it. Closing that window, another join and removing the server drop it. One that comes during a
// sign-out waits for the end of that, and then finds nobody signed in.
#pragma once
#include <QObject>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include "account/store.h"
#include "pager/accounts.h"
#include "pager/launch.h"
#include "pager/model.h"

namespace fugue::pager {

class PagerWindow;

class AccountControl : public QObject {
    Q_OBJECT
public:
    // now: how things are, from files only. saved: cfg's account was changed and has to be written. refresh: show the
    // accounts anew.
    AccountControl(PagerWindow& window, account::Config& cfg, AccountTools tools, std::function<Status()> now,
                   std::function<void()> saved, std::function<void()> refresh);

    // A join is starting: none waits any more.
    void joinStarts() { pending_.reset(); }
    // Every join comes by here first, however it was asked for: when srv lacks its account (PagerWindow::needsAccount), asks
    // for that and keeps the join.
    bool holdJoin(const Status& st, const account::Server& srv);
    // A game joined to srv has ended. Whether that was for want of an account; that is then asked for and the join kept, or,
    // after a sign-in since, the player told to join again. st: as things are now.
    bool gameEnded(const Status& st, const account::Server& srv, const GameEnd& end);
    // Clear cache, once the player has confirmed it (cache.h). The files go at once. A saved SS14 account is signed out as by
    // its row, and like that also when its service does not answer; at the end the window says how it went.
    void clearCache();
    // The launcher ends. A sign-out goes on without it once its program has begun: waits for that, a moment at most.
    void leaving();

private:
    struct Pending {
        QString addr;
        bool hub = false, noGuests = false;
        AccountKind kind = AccountKind::Byond;
        QString why;
        bool asked = false;  // the window is open for it, rather than busy with another sign-in or a sign-out
    };
    struct Job {
        std::function<AccountResult()> work;
        std::function<void(const AccountResult&)> done;
    };
    void run(AccountKind kind, Job job);
    void next(AccountKind kind);
    void hold(Pending p);
    void waitIsOver(AccountKind kind);
    void goOn(AccountKind kind, bool asGuest);
    void signIn(AccountKind kind, const QString& name, const QString& password, const QString& code);
    // then: in place of what a sign-out does last, told what the player has to know ("" when all went well).
    void signOut(AccountKind kind, std::function<void(const std::string& problem)> then = {});
    void useSaved(const QString& name);
    void playAsGuest(AccountKind kind);
    void remember(AccountKind kind, const std::string& name);
    void log(AccountKind kind, const std::string& text);

    PagerWindow& window_;
    account::Config& cfg_;
    const AccountTools tools_;
    const std::function<Status()> now_;
    const std::function<void()> saved_, refresh_;
    std::map<AccountKind, std::deque<Job>> jobs_;  // one at a time for each kind, in order
    std::optional<Pending> pending_;
    bool goingOn_ = false;
};

}  // namespace fugue::pager
