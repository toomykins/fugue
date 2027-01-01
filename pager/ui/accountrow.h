// One account under the server list: whose it is, how it stands, and what can be done about it. "Not signed in | Sign in ·
// Play as guest", "Someone | Sign out", "Playing as a guest | Sign in", "Someone, sign-in ended | Sign in", and with nothing
// to press "Signing out..." and an account that Fugue was started with.
// Object names: who, notsignedin, signinlink, guest, account; look::called for the other kinds.
#pragma once
#include <QWidget>
#include "pager/accounts.h"

class QLabel;
class QPushButton;

namespace fugue::pager {

namespace look {
class ElidedLabel;
}

class AccountRow : public QWidget {
    Q_OBJECT
public:
    AccountRow(const AccountType& type, QWidget* parent);
    // busy: a sign-in to it runs. leaving: a sign-out. alone: there is no other account to tell it from, so the service is not named.
    void set(const AccountStatus& s, bool busy, bool leaving, bool alone);
    QString text() const;  // who plays, whole

signals:
    void signInPressed();
    void signOutPressed();
    void guestPressed();

private:
    AccountState state_ = AccountState::None;
    QLabel *service_, *nobody_, *bar_, *dot_;
    look::ElidedLabel* who_;
    QPushButton *signIn_, *guest_, *account_;
};

}  // namespace fugue::pager
