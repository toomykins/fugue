#include "pager/ui/accountrow.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include "pager/ui/icons.h"
#include "pager/ui/look.h"

namespace fugue::pager {

AccountRow::AccountRow(const AccountType& type, QWidget* parent) : QWidget(parent) {
    auto named = [&](const char* n) { return look::called(type.kind, n); };
    setObjectName(named("accountrow"));
    auto* across = new QHBoxLayout(this);
    across->setContentsMargins(0, 0, 0, 0);
    across->setSpacing(6);
    auto* mark = new QLabel(this);
    mark->setObjectName(named("accountavatar"));
    mark->setPixmap(icons::avatar(16));
    mark->setFixedSize(16, 16);
    across->addWidget(mark);
    auto* down = new QVBoxLayout;
    down->setSpacing(1);
    across->addLayout(down, 1);
    service_ = new QLabel(type.name, this);
    service_->setObjectName(named("service"));
    service_->setStyleSheet(QString("color:%1;").arg(look::kDim));
    down->addWidget(service_);
    auto* line = new QHBoxLayout;
    line->setSpacing(6);
    down->addLayout(line);
    nobody_ = new QLabel("<b>Not signed in</b>", this);
    nobody_->setObjectName(named("notsignedin"));
    who_ = new look::ElidedLabel(this);
    who_->setObjectName(named("who"));
    bar_ = new QLabel("|", this);
    signIn_ = look::link("Sign in", this, qPrintable(named("signinlink")));
    dot_ = new QLabel("\xc2\xb7", this);
    guest_ = look::link("Play as guest", this, qPrintable(named("guest")));
    account_ = look::link({}, this, qPrintable(named("account")));
    for (QWidget* w : std::initializer_list<QWidget*>{nobody_, who_, bar_, signIn_, dot_, guest_, account_})
        line->addWidget(w);
    line->addStretch(1);
    connect(signIn_, &QPushButton::clicked, this, &AccountRow::signInPressed);
    connect(guest_, &QPushButton::clicked, this, &AccountRow::guestPressed);
    connect(account_, &QPushButton::clicked, this,
            [this] { state_ == AccountState::SignedIn ? emit signOutPressed() : emit signInPressed(); });
    AccountStatus nobody;
    nobody.kind = type.kind;
    set(nobody, false, false, true);
}

void AccountRow::set(const AccountStatus& s, bool busy, bool leaving, bool alone) {
    state_ = s.state;
    // An account that has to sign in again without its sign-in having run out has none on this computer.
    if (state_ == AccountState::Ended && !s.until) state_ = AccountState::None;
    const bool fixed = leaving || s.handedOver, none = !fixed && state_ == AccountState::None,
               guest = state_ == AccountState::Guest;
    service_->setVisible(!alone);
    for (QWidget* w : std::initializer_list<QWidget*>{nobody_, signIn_, dot_, guest_}) w->setVisible(none);
    for (QWidget* w : std::initializer_list<QWidget*>{bar_, account_}) w->setVisible(!fixed);
    who_->setVisible(!none);
    if (none) account_->hide();
    QFont f = who_->font();
    f.setBold(!guest && !fixed);
    who_->setFont(f);
    if (none)
        who_->say({});
    else if (leaving)
        who_->say("Signing out\xe2\x80\xa6");
    else if (s.handedOver)
        who_->say(kHandedOverAccount);
    else if (guest)
        who_->say("Playing as a guest");
    else
        who_->say({}, QString::fromStdString(s.name), state_ == AccountState::Ended ? ", sign-in ended" : "");
    // The gear menu calls it Logout, too.
    account_->setText(state_ != AccountState::SignedIn ? "Sign in" : alone ? "Logout" : "Sign out");
    for (QPushButton* b : {signIn_, guest_, account_}) b->setEnabled(!busy && !fixed);
}

QString AccountRow::text() const { return who_->text(); }

}  // namespace fugue::pager
