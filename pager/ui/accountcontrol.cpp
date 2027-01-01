#include "pager/ui/accountcontrol.h"
#include <QDialog>
#include <QElapsedTimer>
#include <QFile>
#include <QThread>
#include <memory>
#include <utility>
#include "pager/cache.h"
#include "pager/launch.h"
#include "pager/opendream.h"
#include "pager/ui/pagerwindow.h"

namespace fugue::pager {
namespace {
QString Q(const std::string& s) { return QString::fromStdString(s); }

void wipe(std::string& s) {
    volatile char* p = s.data();
    for (size_t i = 0; i < s.size(); i++) p[i] = 0;
    s.clear();
}

QString waitText(AccountKind kind) {
    return QString("Signing out of %1 first\xe2\x80\xa6").arg(accountType(kind).name);
}
}  // namespace

AccountControl::AccountControl(PagerWindow& window, account::Config& cfg, AccountTools tools,
                               std::function<Status()> now, std::function<void()> saved, std::function<void()> refresh)
    : window_(window),
      cfg_(cfg),
      tools_(std::move(tools)),
      now_(std::move(now)),
      saved_(std::move(saved)),
      refresh_(std::move(refresh)) {
    using W = PagerWindow;
    connect(&window_, &W::stateWanted, this, [this] { window_.updateState(now_()); });
    connect(&window_, &W::signInRequested, this,
            [this](const QString& name, const QString& password, const QString& code, AccountKind kind) {
                signIn(kind, name, password, code);
            });
    connect(&window_, &W::signOutRequested, this, [this](AccountKind kind) { signOut(kind); });
    connect(&window_, &W::savedSignInChosen, this, &AccountControl::useSaved);
    connect(&window_, &W::guestRequested, this, &AccountControl::playAsGuest);
    connect(&window_, &W::accountApplied, this, [this](const QString& name) {
        remember(AccountKind::Byond, name.toStdString());
        refresh_();
    });
    connect(&window_, &W::autoSignInChanged, this, [this](bool on) {
        if (std::string e; !setAutoSignIn(on, &e)) log(AccountKind::Byond, "could not save the preference: " + e);
    });
    connect(&window_, &W::accountNeeded, this, [this](const QString& addr, bool hub, const QString& why) {
        hold({addr, hub, false, accountFor(addr.toStdString()), why});
    });
    connect(&window_, &W::serverRemoved, this, [this](const QString& addr) {
        if (!pending_ || pending_->addr != addr) return;
        waitIsOver(pending_->kind);
        pending_.reset();
    });
    connect(window_.signInDialog(), &QDialog::rejected, this, [this] {
        if (pending_ && pending_->asked) pending_.reset();
    });
}

// ---------------------------------------------------------------- the join that waits

bool AccountControl::holdJoin(const Status& st, const account::Server& srv) {
    window_.updateState(st);
    if (!window_.needsAccount(st, srv) || (goingOn_ && !window_.signingOut(accountFor(srv.addr)))) return false;
    if (const auto b = blocker(st, srv)) window_.appendLog("pager: " + Q(*b));
    hold({Q(srv.addr), srv.hub, false, accountFor(srv.addr), window_.whySignIn(st, srv)});
    return true;
}

bool AccountControl::gameEnded(const Status& st, const account::Server& srv, const GameEnd& end) {
    if (!isOpenDream(srv.addr)) return false;
    if (end.code == kOpenDreamSignInEnded) return holdJoin(st, srv);
    if (end.code != kOpenDreamNeedsAccount) return false;
    if (end.guest && !window_.signingOut(AccountKind::Ss14) && !joinsAsGuest(st, srv)) {
        window_.setStatus("You are signed in to Space Station 14 now. Join again to play there with your account.");
        return true;
    }
    hold({Q(srv.addr), srv.hub, true, accountFor(srv.addr), "This server only lets in players with an account."});
    return true;
}

void AccountControl::hold(Pending p) {
    if (window_.signingOut(p.kind)) {
        p.asked = false;
        window_.setAccountStatus(waitText(p.kind));
        pending_ = std::move(p);
        return;
    }
    p.asked = !window_.signingIn();
    pending_ = std::move(p);
    window_.showSignIn(pending_->kind, pending_->why);
}

// Takes away what hold() said about a sign-out, and nothing that was said since.
void AccountControl::waitIsOver(AccountKind kind) {
    if (window_.statusText() == waitText(kind)) window_.setStatus({});
}

void AccountControl::goOn(AccountKind kind, bool asGuest) {
    const auto p = std::exchange(pending_, {});
    if (!p) return;
    if (p->kind != kind) {
        if (!p->asked) hold(*p);  // it came while this sign-in ran
        return;
    }
    if (asGuest && p->noGuests) {
        window_.setAccountStatus("That server only lets in players with an account.");
        return;
    }
    goingOn_ = true;
    emit window_.joinRequested(p->addr, p->hub, Q(cfg_.account));
    goingOn_ = false;
}

// ---------------------------------------------------------------- the accounts

void AccountControl::run(AccountKind kind, Job job) {
    auto& queue = jobs_[kind];
    queue.push_back(std::move(job));
    if (queue.size() == 1) next(kind);
}

void AccountControl::next(AccountKind kind) {
    auto result = std::make_shared<AccountResult>();
    QThread* t = QThread::create([result, work = jobs_[kind].front().work] { *result = work(); });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    connect(t, &QThread::finished, this, [this, kind, result] {
        auto& queue = jobs_[kind];
        const auto done = std::move(queue.front().done);
        queue.pop_front();
        if (!queue.empty()) next(kind);
        done(*result);
    });
    t->start();
}

void AccountControl::log(AccountKind kind, const std::string& text) {
    window_.appendLog(QString("[pager] %1 account: %2").arg(accountType(kind).name, Q(text)));
}

void AccountControl::remember(AccountKind kind, const std::string& name) {
    if (accountType(kind).setSaved(cfg_, name)) saved_();
}

void AccountControl::signIn(AccountKind kind, const QString& name, const QString& password, const QString& code) {
    window_.setSigningIn(true, kind);
    window_.setAccountNotice({});
    auto secret = std::make_shared<std::string>(password.toStdString());
    run(kind, {[kind, secret, tools = tools_, name = name.toStdString(), code = code.toStdString()] {
                   const AccountResult r = accountType(kind).signIn(tools, name, *secret, code);
                   wipe(*secret);
                   return r;
               },
               [this, kind](const AccountResult& r) {
                   if (r.ok) {
                       remember(kind, r.name);
                       log(kind, "signed in as " + r.name + (r.detail.empty() ? "" : ". " + r.detail));
                       refresh_();
                       window_.setSigningIn(false, kind);
                       window_.closeSignIn(kind);
                       window_.clearAccountStatus();
                       window_.setAccountNotice(Q(r.warning));
                       if (!r.warning.empty()) log(kind, r.warning);
                       goOn(kind, false);
                       return;
                   }
                   log(kind, "sign-in failed: " + (r.detail.empty() ? r.error : r.detail));
                   if (r.needsCode)
                       window_.askForCode(Q(r.error), kind);
                   else {
                       window_.setSigningIn(false, kind);
                       window_.setSignInError(Q(r.error), kind);
                   }
                   if (!pending_ || pending_->asked) return;
                   if (pending_->kind != kind)
                       hold(*pending_);
                   else
                       pending_->asked = !window_.signingOut(kind);  // the window is open for it from now on
               }});
}

void AccountControl::signOut(AccountKind kind, std::function<void(const std::string&)> then) {
    if (window_.signingOut(kind)) return;
    window_.setSigningOut(true, kind);
    window_.setAccountNotice({});
    auto was = std::make_shared<AccountStatus>();
    run(kind, {[kind, was, tools = tools_, cfg = cfg_] {
                   *was = accountType(kind).status(cfg);
                   return accountType(kind).signOut(tools);
               },
               [this, kind, was, then = std::move(then)](const AccountResult& r) {
                   remember(kind, {});
                   for (const std::string& s : {r.error, r.detail})
                       if (!s.empty()) log(kind, "sign-out: " + s);
                   refresh_();
                   window_.setSigningOut(false, kind);
                   const bool waiting = pending_ && pending_->kind == kind && !pending_->asked;
                   waitIsOver(kind);
                   const std::string problem = signOutProblem(*was, accountType(kind).status(cfg_), r);
                   if (then)
                       then(problem);
                   else if (!problem.empty())
                       window_.setAccountStatus(Q(problem));
                   if (waiting) {
                       const Pending p = *std::exchange(pending_, {});
                       emit window_.joinRequested(p.addr, p.hub, Q(cfg_.account));
                   } else if (!then && kind == AccountKind::Byond)
                       window_.showSignIn();
               }});
}

void AccountControl::clearCache() {
    const AccountKind kind = AccountKind::Ss14;
    if (window_.signingOut(kind)) return;
    const QString file = Q(ss14AccountPath());
    const CachePlan plan = planClearCache();
    std::string err;
    const CachePlan done = pager::clearCache(&err);
    for (const CacheItem& i : done.items) window_.appendLog("[pager] clear cache: removed " + Q(i.path));
    if (!err.empty()) window_.appendLog("[pager] clear cache: " + Q(err));
    refresh_();
    const auto finish = [this, file, plan, bytes = done.bytes(), failed = !err.empty()](const std::string& problem) {
        uint64_t all = bytes;
        for (const CacheItem& i : plan.items)
            if (i.signIn == AccountKind::Ss14 && !QFile::exists(file)) {
                window_.appendLog("[pager] clear cache: removed " + file);
                all += i.bytes;
            }
        const QString text = failed ? QString("Some cached files could not be removed. Open Details to see why.")
                                    : QString("Cleared the cache (%1).").arg(Q(humanBytes(all)));
        if (problem.empty()) return window_.setStatus(text, failed);
        window_.setAccountStatus(text + " " + Q(problem));
    };
    if (!QFile::exists(file) && !QFile::exists(file + ".new")) return finish({});
    window_.setStatus("Clearing the cache\xe2\x80\xa6");
    signOut(kind, finish);
}

void AccountControl::leaving() {
    const QString file = Q(ss14AccountPath());
    QElapsedTimer t;
    for (t.start(); window_.signingOut(AccountKind::Ss14) && QFile::exists(file) && t.elapsed() < 2000;)
        QThread::msleep(20);
}

// The identity this computer has is the sign-in: only the account to play as changes.
void AccountControl::useSaved(const QString& name) {
    const AccountKind kind = AccountKind::Byond;
    remember(kind, name.toStdString());
    if (std::string e; !rememberGuest(false, &e, kind)) log(kind, "could not forget the guest choice: " + e);
    log(kind, "using this computer's saved sign-in for " + name.toStdString());
    refresh_();
    window_.clearAccountStatus();
    goOn(kind, false);
}

void AccountControl::playAsGuest(AccountKind kind) {
    std::string e;
    const bool ok = accountType(kind).playAsGuest(cfg_, &e);
    remember(kind, {});
    refresh_();
    if (!ok) {
        log(kind, "playing as a guest: " + e);
        const AccountState s = accountType(kind).status(cfg_).state;
        if (s == AccountState::SignedIn || s == AccountState::Ended)  // a join would still use it
            return window_.setSignInError("You cannot play as a guest yet: " + Q(e) + ".", kind);
    }
    window_.clearAccountStatus();
    goOn(kind, true);
}

}  // namespace fugue::pager
