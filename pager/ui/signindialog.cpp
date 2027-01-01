#include "pager/ui/signindialog.h"
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <algorithm>
#include "account/records.h"
#include "pager/cache.h"
#include "pager/ui/look.h"

namespace fugue::pager {
namespace {
QString Q(const std::string& s) { return QString::fromStdString(s); }
constexpr int kWidth = 440;
const char* const kPlain = "white";
}  // namespace

QWidget* SignInDialog::Page::who() const { return saved ? static_cast<QWidget*>(saved) : name; }

SignInDialog::SignInDialog(QWidget* parent) : QDialog(parent) {
    setObjectName("signindialog");
    setWindowTitle("Sign in");
    setWindowModality(Qt::WindowModal);
    rows_ = new QVBoxLayout(this);
    rows_->setSpacing(10);
    choices_ = new QWidget(this);
    choices_->setObjectName("accountchoice");
    choices_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    choiceRow_ = new QHBoxLayout(choices_);
    choiceRow_->setContentsMargins(0, 0, 0, 0);
    choiceRow_->setSpacing(0);
    (new QButtonGroup(choices_))->setObjectName("accountkinds");
    rows_->addWidget(choices_);
    turnTo(kind_);
}

SignInDialog::Page& SignInDialog::page(AccountKind kind) {
    Page& p = pages_[kind];
    if (p.type) return p;
    p.type = &accountType(kind);
    const bool byond = kind == AccountKind::Byond;
    const QString service = p.type->name;
    auto called = [kind](const char* n) { return look::called(kind, n); };

    p.choice = new QPushButton(service, choices_);
    p.choice->setObjectName(called("choice"));
    p.choice->setProperty("choice", true);
    p.choice->setCheckable(true);
    p.choice->setAutoDefault(false);
    choices_->findChild<QButtonGroup*>("accountkinds")->addButton(p.choice);
    choiceRow_->addWidget(p.choice, 1);
    connect(p.choice, &QPushButton::clicked, this, [this, kind] {
        if (kind != kind_) turnTo(kind);
    });

    p.box = new QWidget(this);
    p.box->setObjectName(called("page"));
    auto* v = new QVBoxLayout(p.box);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(8);
    auto* top = new QHBoxLayout;
    auto* mark = new QLabel(p.box);
    mark->setPixmap(QApplication::windowIcon().pixmap(40, 40));  // Fugue's icon (app/launcher.cpp)
    mark->setFixedSize(40, 40);
    top->addWidget(mark, 0, Qt::AlignTop);
    auto* intro = new QLabel(QString("<b>Sign in with your %1 account</b><br><span style=\"color:%2;\">%3</span>")
                                 .arg(service, look::kDim, p.type->about),
                             p.box);
    intro->setWordWrap(true);
    top->addWidget(intro, 1, Qt::AlignVCenter);
    v->addLayout(top);

    auto* g = new QGridLayout;
    g->setHorizontalSpacing(8);
    g->setVerticalSpacing(6);
    g->setColumnStretch(1, 1);
    if (byond) {
        p.saved = new QComboBox(p.box);
        p.saved->setEditable(true);
        p.saved->setInsertPolicy(QComboBox::NoInsert);
        p.saved->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);  // however long a name
        p.name = p.saved->lineEdit();
    } else
        p.name = new QLineEdit(p.box);
    p.who()->setObjectName(called("username"));
    p.who()->setMinimumWidth(200);
    p.name->setPlaceholderText(service + " username");
    auto secret = [&p](const QString& name, const char* hint) {
        auto* e = new QLineEdit(p.box);
        e->setObjectName(name);
        e->setPlaceholderText(hint);
        return e;
    };
    p.password = secret(called("password"), "Password");
    p.password->setEchoMode(QLineEdit::Password);
    // These open the player's browser; Fugue itself sends nothing.
    auto web = [&p](const QString& name, const char* url, const char* text) {
        auto* l = new QLabel(look::anchor(url, text), p.box);
        l->setObjectName(name);
        l->setTextFormat(Qt::RichText);
        l->setOpenExternalLinks(true);
        return l;
    };
    g->addWidget(new QLabel("Account:", p.box), 0, 0);
    g->addWidget(p.who(), 0, 1);
    g->addWidget(web(called("getaccount"), p.type->createUrl, "Get an account"), 0, 2);
    g->addWidget(new QLabel("Password:", p.box), 1, 0);
    g->addWidget(p.password, 1, 1);
    g->addWidget(web(called("forgotpassword"), p.type->forgotUrl, "Forgot password?"), 1, 2);
    if (p.type->mayNeedCode) {
        p.codeLabel = new QLabel("Code:", p.box);
        p.code = secret(called("code"), "Two-factor code");
        p.code->setInputMethodHints(Qt::ImhPreferNumbers);
        p.haveCode = look::link("I have a two-factor code", p.box, qPrintable(called("havecode")));
        p.haveCode->setAutoDefault(false);
        g->addWidget(p.codeLabel, 2, 0);
        g->addWidget(p.code, 2, 1);
        g->addWidget(p.haveCode, 3, 1, Qt::AlignLeft);
        connect(p.haveCode, &QPushButton::clicked, this, [this, &p] {
            showCode(p, true);
            p.code->setFocus();
        });
    }
    v->addLayout(g);

    auto text = [&p, v](const QString& name) {
        auto* l = new QLabel(p.box);
        l->setObjectName(name);
        l->setWordWrap(true);
        l->setTextFormat(Qt::PlainText);
        return l;
    };
    p.note = text(called("signinnote"));
    p.note->setStyleSheet(QString("color:%1;").arg(look::kDim));
    v->addWidget(p.note);
    if (byond) {
        autoBox_ = look::checkBox("Sign in automatically when Fugue starts", p.box, "autosignin");
        autoBox_->setChecked(auto_);
        v->addWidget(autoBox_);
        connect(autoBox_, &QCheckBox::toggled, this, &SignInDialog::autoSignInChanged);
    }
    p.message = text(called("signinmsg"));
    p.message->hide();
    v->addWidget(p.message);

    v->addStretch(1);
    auto* h = new QHBoxLayout;
    p.guest = look::link("Play as guest", p.box, qPrintable(called("dlgguest")));
    p.ok = look::pill("Sign in", p.box, qPrintable(called("signin")));
    p.cancel = look::pill("Cancel", p.box, qPrintable(called("signincancel")));
    p.cancel->setAutoDefault(false);
    h->addWidget(p.guest);
    h->addStretch(1);
    h->addWidget(p.ok);
    h->addWidget(p.cancel);
    v->addLayout(h);
    rows_->addWidget(p.box);

    connect(p.name, &QLineEdit::textChanged, this, [this, &p] {
        p.needsCode = false;  // that was about another account
        updateNote(p);
    });
    connect(p.ok, &QPushButton::clicked, this, [this, &p] { send(p); });
    connect(p.cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(p.guest, &QPushButton::clicked, this, [this, kind] {
        accept();
        emit guestRequested(kind);
    });
    p.box->hide();
    showCode(p, false);
    updateNote(p);
    return p;
}

void SignInDialog::setState(const account::Config& cfg, const Status& st) {
    const auto good = [](const Status& s, AccountKind kind) {
        const AccountStatus* a = s.of(kind);
        return a && a->state == AccountState::SignedIn && !(kind == AccountKind::Byond && s.keyTxtErr);
    };
    for (auto& [kind, p] : pages_)
        if (p.asking && good(st, kind) && !good(st_, kind)) say(p, {}, kPlain);  // it was settled by another way
    cfg_ = cfg;
    st_ = st;
    usable_.clear();
    const AccountTools tools{cfg.keytxt, {}, st.openDream};
    for (const AccountType* t : accountTypes())
        if (t->available(tools)) {
            const AccountStatus* s = st.of(t->kind);
            usable_[t->kind] = s ? *s : t->status(cfg);
            page(t->kind);
        }
    if (!usable_.contains(kind_) && !busy()) turnTo(AccountKind::Byond);
    for (auto& [kind, p] : pages_) {
        p.choice->setVisible(usable_.contains(kind));
        updateNote(p);
    }
    choices_->setVisible(usable_.size() > 1);
    fit();
}

void SignInDialog::turnTo(AccountKind kind) {
    clearSecrets();
    kind_ = kind;
    Page& now = page(kind);
    for (auto& [k, p] : pages_) {
        p.box->setVisible(&p == &now);
        p.ok->setDefault(&p == &now);
    }
    now.choice->setChecked(true);
    choices_->setVisible(usable_.size() > 1);
    fit();
}

void SignInDialog::ask(AccountKind kind, const QString& why) {
    if (!busy()) {
        Page& p = page(kind);
        const QString kept = p.name->text().trimmed();
        const auto it = usable_.find(kind);
        const AccountStatus is = it == usable_.end() ? AccountStatus{} : it->second;
        const bool ended = is.state == AccountState::Ended;
        if (p.saved) {
            // This computer's saved identities (pager/cache.h), the account in use first with its own spelling.
            QStringList names;
            if (!cfg_.account.empty()) names << Q(cfg_.account);
            for (const auto& n : savedSignInNames())
                if (std::ranges::none_of(names, [&](const QString& h) { return account::ckey(h.toStdString()) == n; }))
                    names << Q(n);
            const QSignalBlocker hold(p.saved);
            p.saved->clear();
            p.saved->addItems(names);
            p.saved->setEditText(!kept.isEmpty() ? kept : names.isEmpty() ? QString() : names.first());
        } else if (kept.isEmpty() || ended)
            p.name->setText(Q(is.name));
        showCode(p, false);
        turnTo(kind);
        if (!why.isEmpty())
            say(p, why, kPlain);
        else if (ended && p.name->text().trimmed() == Q(is.name))
            say(p,
                (p.saved ? "" : "This sign-in has ended. ") + QString("Sign in again to play as %1.").arg(Q(is.name)),
                look::kDim);
        else
            say(p, {}, kPlain);
        p.asking = true;
        updateNote(p);
        const QString name = p.name->text();
        (name.isEmpty() || (p.saved && hasSavedSignIn(name)) ? p.who() : p.password)->setFocus();
    }
    show();
    raise();
}

void SignInDialog::send(Page& p) {
    if (busy()) return;
    const QString name = p.name->text().trimmed(), password = p.password->text();
    if (!name.isEmpty() && password.isEmpty() && p.saved && hasSavedSignIn(name)) {
        say(p, {}, kPlain);
        accept();
        emit savedSignInChosen(name);
        return;
    }
    if (name.isEmpty() || password.isEmpty()) {
        say(p, QString("Enter your %1 username and password.").arg(p.type->name), look::kBad);
        (name.isEmpty() ? p.who() : p.password)->setFocus();
        return;
    }
    const QString code = p.code && !p.code->isHidden() ? p.code->text().trimmed() : QString();
    if (p.needsCode && code.isEmpty()) {
        say(p, "Enter the two-factor code.", look::kBad);
        p.code->setFocus();
        return;
    }
    p.sentCode = !code.isEmpty();
    emit signInRequested(name, password, code, p.type->kind);
}

void SignInDialog::submit(AccountKind kind, const QString& name, const QString& password) {
    if (isHidden() || kind != kind_) ask(kind);
    Page& p = page(kind);
    p.name->setText(name);
    p.password->setText(password);
    p.ok->click();
}

void SignInDialog::setBusy(AccountKind kind, bool on) {
    Page& p = page(kind);
    p.busy = on;
    for (QWidget* w : std::initializer_list<QWidget*>{p.who(), p.password, p.code, p.haveCode, p.ok, p.cancel})
        if (w) w->setEnabled(!on);
    p.ok->setText(on ? "Signing in\xe2\x80\xa6" : "Sign in");
    choices_->setEnabled(!busy());
    if (on)
        say(p, {}, kPlain);
    else
        clearSecrets();
    updateNote(p);
}

void SignInDialog::setError(AccountKind kind, const QString& text) {
    Page& p = page(kind);
    if (!text.isEmpty() && isHidden()) {
        turnTo(kind);
        show();
        raise();
    }
    say(p, text, look::kBad);
}

void SignInDialog::askForCode(AccountKind kind, const QString& text) {
    Page& p = page(kind);
    // The password stays for the one attempt that adds the code.
    const QString password = p.sentCode ? QString() : p.password->text();
    setBusy(kind, false);
    p.needsCode = true;
    if (isHidden()) turnTo(kind);
    showCode(p, true);
    p.password->setText(password);
    setError(kind, text);
    if (p.sentCode)
        say(p, text + " Enter your password and a new code.", look::kBad);
    else
        say(p, text, kPlain);
    (password.isEmpty() ? p.password : p.code)->setFocus();
}

void SignInDialog::showCode(Page& p, bool on) {
    if (!p.code) return;
    if (!on) p.needsCode = false;
    p.code->setVisible(on);
    p.codeLabel->setVisible(on);
    p.haveCode->setVisible(!on);
    fit();
}

void SignInDialog::say(Page& p, const QString& text, const char* colour) {
    p.asking = false;
    p.message->setText(shortened(p.message, text));
    p.message->setToolTip(p.message->text() == text ? QString() : text);
    p.message->setStyleSheet(QString("color:%1;").arg(colour));
    p.message->setVisible(!text.isEmpty());
    fit();
}

QString SignInDialog::messageText(AccountKind kind) const {
    const auto it = pages_.find(kind);
    return it == pages_.end() || it->second.message->isHidden() ? QString() : it->second.message->text();
}

void SignInDialog::updateNote(Page& p) {
    const QString name = p.name->text().trimmed(), service = p.type->name;
    const auto it = usable_.find(p.type->kind);
    // A join always uses a signed-in SS14 account (AccountType::playAsGuest), so guest is not a choice then.
    const bool noGuest = !p.saved && it != usable_.end() && it->second.state == AccountState::SignedIn;
    p.guest->setEnabled(!p.busy && !noGuest);
    QString note = "Your password goes to " + service + " once, to fetch this computer's sign-in, and is never saved.";
    if (noGuest)
        note = QString("You are signed in as %1. To play as a guest, sign out first.").arg(Q(it->second.name));
    else if (p.saved && hasSavedSignIn(name))
        note =
            "This computer already has a sign-in for " + name + ": no password needed. Type it only to sign in again.";
    p.note->setText(shortened(p.note, note));
    p.guest->setToolTip(noGuest ? p.note->text() : QString());
    fit();
}

// Whether this computer holds a working sign-in for that BYOND account: its identity file, and the key.txt block the join
// check wants (model.cpp check).
bool SignInDialog::hasSavedSignIn(const QString& name) const {
    if (name.trimmed().isEmpty()) return false;
    // Only a real ~/.fugue/identity-<ckey>: an explicit $FUGUE_IDENTITY answers for ANY name, and must not sign in as one.
    const auto names = savedSignInNames();
    if (std::ranges::find(names, account::ckey(name.trimmed().toStdString())) == names.end()) return false;
    account::Config c = cfg_;
    c.account = name.trimmed().toStdString();
    const Status s = check(c);
    return s.hasIdentity && !s.keyTxtErr;
}

void SignInDialog::setAutoSignIn(bool on) {
    auto_ = on;
    if (!autoBox_) return;
    const QSignalBlocker hold(autoBox_);
    autoBox_->setChecked(on);
}

bool SignInDialog::busy(AccountKind kind) const {
    const auto it = pages_.find(kind);
    return it != pages_.end() && it->second.busy;
}
bool SignInDialog::busy() const {
    return std::ranges::any_of(pages_, [](const auto& p) { return p.second.busy; });
}

void SignInDialog::clearSecrets() {
    for (auto& [kind, p] : pages_) {
        if (p.password) p.password->clear();
        if (p.code) p.code->clear();
    }
}

void SignInDialog::hideEvent(QHideEvent* e) {
    if (!e->spontaneous()) clearSecrets();
    QDialog::hideEvent(e);
}

// Enter in the name field goes on to the password where one is needed.
void SignInDialog::keyPressEvent(QKeyEvent* e) {
    const Page& p = page(kind_);
    if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) &&
        (focusWidget() == p.who() || focusWidget() == p.name) && p.password->text().isEmpty() &&
        !(p.saved && hasSavedSignIn(p.name->text()))) {
        p.password->setFocus();
        return;
    }
    QDialog::keyPressEvent(e);
}

QString SignInDialog::shortened(const QLabel* label, const QString& text) const {
    const QMargins m = layout()->contentsMargins();
    return look::shortWords(text, label->fontMetrics(), kWidth - m.left() - m.right());
}

// As high as the page needs at the smallest width: a wrapped sentence is never cut off. A width the player gave it stays.
void SignInDialog::fit() {
    if (!pages_.contains(kind_) || !pages_[kind_].box) return;
    for (QLayout* l : {pages_[kind_].box->layout(), layout()}) {
        l->invalidate();
        l->activate();
    }
    const int width = std::max(kWidth, layout()->totalMinimumSize().width());
    setMinimumSize(width, std::max(layout()->totalHeightForWidth(width), layout()->totalMinimumSize().height()));
    resize(this->width() > fitted_ ? std::max(width, this->width()) : width, minimumHeight());
    fitted_ = width;
}

}  // namespace fugue::pager
