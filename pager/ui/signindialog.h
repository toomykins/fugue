// The Sign in window, for every kind of account this Fugue can use (pager/accounts.h): a choice at the top and a page for
// each. With one kind there is no choice, and nothing about the other is on it.
// It only asks. Signing in is a signal, the caller runs it on another thread and reports back; the passwords and codes are
// in the fields alone and leave them when an attempt ends, the page changes or the window closes.
// BYOND's page also offers this computer's saved identities, which sign in without a password, and the automatic sign-in.
#pragma once
#include <QDialog>
#include <map>
#include "account/store.h"
#include "pager/accounts.h"
#include "pager/model.h"

class QCheckBox;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

namespace fugue::pager {

class SignInDialog : public QDialog {
    Q_OBJECT
public:
    explicit SignInDialog(QWidget* parent = nullptr);
    void setState(const account::Config& cfg, const Status& st);

    // Opens it on the page of that account; why says what the sign-in is for. While an attempt runs its page stays.
    void ask(AccountKind kind, const QString& why = {});
    AccountKind kind() const { return kind_; }

    void setBusy(AccountKind kind, bool busy);               // an attempt starts or ends
    void setError(AccountKind kind, const QString& text);    // opens the window again if it was closed meanwhile
    void askForCode(AccountKind kind, const QString& text);  // the attempt ended for want of a second factor
    bool busy() const;                                       // an attempt runs on either page
    bool busy(AccountKind kind) const;
    QString messageText(AccountKind kind) const;
    void setAutoSignIn(bool on);

    // Fills a page and presses Sign in.
    void submit(AccountKind kind, const QString& name, const QString& password);

signals:
    void signInRequested(const QString& name, const QString& password, const QString& code, AccountKind kind);
    void savedSignInChosen(const QString& name);  // BYOND: with the identity this computer has
    void guestRequested(AccountKind kind);        // the window has closed; setError opens it again
    void autoSignInChanged(bool on);

protected:
    void hideEvent(QHideEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    struct Page {
        const AccountType* type = nullptr;
        QWidget* box = nullptr;
        QPushButton* choice = nullptr;
        QComboBox* saved = nullptr;  // BYOND: around name
        QLineEdit *name = nullptr, *password = nullptr, *code = nullptr;
        QLabel *codeLabel = nullptr, *note = nullptr, *message = nullptr;
        QPushButton *haveCode = nullptr, *guest = nullptr, *ok = nullptr, *cancel = nullptr;
        bool busy = false, sentCode = false, needsCode = false;
        bool asking = false;  // the message is what ask() said
        QWidget* who() const;
    };
    Page& page(AccountKind kind);  // built when first needed
    void turnTo(AccountKind kind);
    void send(Page& p);
    void showCode(Page& p, bool on);
    void say(Page& p, const QString& text, const char* colour);
    void updateNote(Page& p);
    void clearSecrets();
    bool hasSavedSignIn(const QString& name) const;
    QString shortened(const QLabel* label, const QString& text) const;  // no word wider than the window
    void fit();

    account::Config cfg_;
    Status st_;
    std::map<AccountKind, AccountStatus> usable_;  // the kinds this Fugue can use
    std::map<AccountKind, Page> pages_;
    AccountKind kind_ = AccountKind::Byond;
    bool auto_ = true;
    int fitted_ = 0;  // the width fit() gave it
    QWidget* choices_;
    QHBoxLayout* choiceRow_;
    QVBoxLayout* rows_;
    QCheckBox* autoBox_ = nullptr;
};

}  // namespace fugue::pager
