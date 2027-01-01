// pager_ui: the window draws the model; sign-in, guest, join and add-server are signals.
// Technical parts sit under Details. Runs offscreen with a temp HOME.
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QMenu>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QDir>
#include <QFile>
#include <QLocalServer>
#include <QSignalSpy>
#include <QSystemTrayIcon>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>
#include "tests/testmain.h"
#include <algorithm>
#include <atomic>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <vector>
#ifndef WIN32
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif
#include "platform/file.h"
#include "pager/launch.h"
#include "pager/ui/display.h"
#include "pager/ui/instance.h"
#include "pager/ui/pagerwindow.h"

using namespace fugue;
using namespace fugue::pager;

class PagerUi : public QObject {
    Q_OBJECT
    QTemporaryDir home_;

    // The window as it starts with accounts in these states; no ss14 state: without the OpenDream program. Row 0 is a BYOND
    // server, row 1 an ss14:// one.
    struct Accounts {
        QString keyTxt;
        std::string name = "Row Tester";
        explicit Accounts(PagerUi& t) : keyTxt(t.home_.path() + "/.fugue/key.txt") {}
        ~Accounts() { QFile::remove(keyTxt); }
        void show(PagerWindow& w, const char* byond, const char* ss14) {
            const auto is = [](const char* a, const char* b) { return a && !qstrcmp(a, b); };
            QFile f(keyTxt);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("BEGIN KEY " + QByteArray::fromStdString(name) + "\nsynthetic\n`\nEND KEY\n");
            f.close();
            account::Config cfg;
            if (is(byond, "signed in") || is(byond, "ended") || is(byond, "held")) cfg.account = name;
            for (const char* addr : {"127.0.0.1:7777", "ss14://127.0.0.1:1212"}) {
                account::Server s;
                s.name = s.addr = addr;
                if (name.size() > 100) s.name = addr + name;
                cfg.servers.push_back(s);
            }
            Status st = check(cfg);
            st.hasIdentity = !cfg.account.empty() && !is(byond, "ended");
            for (AccountStatus& a : st.accounts)
                if (st.hasIdentity) a.state = AccountState::SignedIn;
            if (ss14) {
                st.openDream = "/x/helper";
                AccountStatus s{AccountKind::Ss14, AccountState::None, {}, {}};
                s.handedOver = ss14HandedOver();
                if (is(ss14, "guest")) s.state = AccountState::Guest;
                if (is(ss14, "signed in") || is(ss14, "ended")) s.name = name == "Row Tester" ? "Someone" : name;
                if (is(ss14, "signed in")) s.state = AccountState::SignedIn;
                if (is(ss14, "ended")) s.state = AccountState::Ended, s.until = account::Timestamp{1577836800, 0};
                st.accounts.push_back(s);
            }
            w.setGuestChosen(is(byond, "guest"));
            w.setAutoSignIn(!is(byond, "held"));
            w.setState(cfg, st);
            w.show();
            w.askAtStart(false);
        }
    };
    inline static const QStringList kNobody{"<b>Not signed in</b>", "|", "Sign in", "\u00b7", "Play as guest"};
    // What a row shows: the service, then from left to right.
    static QStringList said(PagerWindow& w, const char* row) {
        QStringList out;
        QCoreApplication::processEvents();
        auto all = w.findChild<QWidget*>(row)->findChildren<QWidget*>();
        std::ranges::sort(all, {}, [](QWidget* x) { return x->objectName().endsWith("service") ? -1 : x->x(); });
        for (QWidget* x : all) {
            if (!x->isVisible()) continue;
            if (auto* l = qobject_cast<QLabel*>(x); l && !l->text().isEmpty()) out << l->text();
            if (auto* b = qobject_cast<QAbstractButton*>(x)) out << b->text();
        }
        return out;
    }

private slots:
    void initTestCase() {
        qputenv("HOME", home_.path().toUtf8());
        for (auto v : {"FUGUE_PAGER_CONFIG", "FUGUE_IDENTITY", "FUGUE_BYOND_SID", "FUGUE_KEYTXT", "XDG_STATE_HOME"})
            qunsetenv(v);
        QDir().mkpath(home_.path() + "/bin");
        QFile f(home_.path() + "/bin/fugue");
        QVERIFY2(f.open(QIODevice::WriteOnly), qPrintable(f.errorString()));
        QCOMPARE(f.write("x"), qint64(1));
        f.close();
        QCOMPARE(platform::chmod((home_.path() + "/bin/fugue").toUtf8().constData(), 0755), 0);
        qputenv("FUGUE_CLIENT", (home_.path() + "/bin/fugue").toUtf8());
    }
    void signedOutOpensOnSignInAndGuestIsOneClick() {
        PagerWindow w;
        account::Config cfg;
        cfg.servers = account::defaultServers();
        w.setState(cfg, check(cfg));
        QCOMPARE(w.page(), PagerWindow::SignInPage);
        QVERIFY(!w.detailsVisible());  // nothing technical on screen
        // the Home row carries no username/password fields: signing in is the separate Sign in window
        QVERIFY(w.findChild<QLabel*>("notsignedin"));
        QVERIFY(!w.signInVisible());
        for (QLineEdit* e : w.findChildren<QLineEdit*>())
            QVERIFY2(e->window() != &w || e->echoMode() != QLineEdit::Password, qPrintable(e->objectName()));
        QSignalSpy guest(&w, &PagerWindow::guestRequested);
        w.findChild<QPushButton*>("guest")->click();
        QCOMPARE(guest.count(), 1);
        w.setState(cfg, check(cfg));  // what the launcher does after saving
        QCOMPARE(w.page(), PagerWindow::ServersPage);
        QCOMPARE(w.accountText(), QString("Playing as a guest"));
        QCOMPARE(w.findChild<QPushButton*>("account")->text(), QString("Sign in"));
        w.findChild<QPushButton*>("account")->click();
        QVERIFY(w.signInVisible());
        QVERIFY(w.signInDialog()->windowModality() != Qt::NonModal);
        // Cancel leaves the guest a guest
        w.signInDialog()->findChild<QPushButton*>("signincancel")->click();
        QVERIFY(!w.signInVisible());
        QCOMPARE(w.page(), PagerWindow::ServersPage);
    }
    // The Sign in window follows stock BYOND 516's login dialog: Account, Password, Get an account / Forgot password?
    // links, an automatic sign-in box, and no "Save password" (Fugue never keeps a password).
    void signInWindowEmitsAndSpeaksPlainly() {
        PagerWindow w;
        account::Config cfg;
        w.setState(cfg, check(cfg));
        w.showSignIn();
        QDialog* d = w.signInDialog();
        QVERIFY(d && d->isVisible());
        QVERIFY(d->findChild<QComboBox*>("username")->isEditable());
        QCOMPARE(d->findChild<QLineEdit*>("password")->echoMode(), QLineEdit::Password);
        QVERIFY(d->findChild<QLabel*>("getaccount")->text().contains("https://secure.byond.com/Join"));
        QVERIFY(d->findChild<QLabel*>("forgotpassword")->text().contains("command=forgot_password"));
        QVERIFY(d->findChild<QCheckBox*>("autosignin"));
        for (QCheckBox* c : d->findChildren<QCheckBox*>())
            QVERIFY2(!c->text().contains("password", Qt::CaseInsensitive), qPrintable(c->text()));
        QVERIFY(d->findChild<QPushButton*>("dlgguest"));
        QSignalSpy spy(&w, &PagerWindow::signInRequested);
        QSignalSpy saved(&w, &PagerWindow::savedSignInChosen);
        w.submitSignIn("", "");
        QCOMPARE(spy.count(), 0);
        QCOMPARE(w.signInErrorText(), QString("Enter your BYOND username and password."));
        w.submitSignIn("NobodySavedHere", "");  // no saved sign-in on this computer: a password is needed
        QCOMPARE(spy.count(), 0);
        QCOMPARE(saved.count(), 0);
        QCOMPARE(w.signInErrorText(), QString("Enter your BYOND username and password."));
        w.submitSignIn("  Some Key ", "hunter2");
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toString(), QString("Some Key"));
        QCOMPARE(spy.at(0).at(1).toString(), QString("hunter2"));
        w.setSigningIn(true);
        QVERIFY(!d->findChild<QPushButton*>("signin")->isEnabled());
        QVERIFY(!d->findChild<QPushButton*>("dlgguest")->isEnabled());
        QVERIFY(!w.findChild<QPushButton*>("guest")->isEnabled());
        w.setSigningIn(false);
        QVERIFY(d->findChild<QLineEdit*>("password")->text().isEmpty());  // never kept past one attempt
        w.setSignInError("Wrong username or password.");
        QCOMPARE(w.signInErrorText(), QString("Wrong username or password."));
        QVERIFY(d->isVisible());  // a failure keeps the window up, with the plain sentence in it
        QCOMPARE(w.page(), PagerWindow::SignInPage);
        // the dialog's own Play as guest closes it and asks for guest
        QSignalSpy guest(&w, &PagerWindow::guestRequested);
        d->findChild<QPushButton*>("dlgguest")->click();
        QCOMPARE(guest.count(), 1);
        QVERIFY(!d->isVisible());
    }
    void signedInShowsServersAndSignOut() {
        PagerWindow w;
        account::Config cfg;
        cfg.account = "UiTester";
        cfg.servers = account::defaultServers();
        account::Account a;
        a.identity = Bytes(8 + 13, 5);
        a.installId = 1;
        a.innerKey = 2;
        QVERIFY(account::saveAccount(cfg.account, a));
        w.setState(cfg, check(cfg));
        QCOMPARE(w.page(), PagerWindow::ServersPage);
        QVERIFY(w.accountText().contains("UiTester"));
        QSignalSpy out(&w, &PagerWindow::signOutRequested);
        auto* b = w.findChild<QPushButton*>("account");
        QCOMPARE(b->text(), QString("Logout"));  // the account row's action label
        b->click();
        QCOMPARE(out.count(), 1);
        // an account saved but with no identity on this box asks for the password, with the name filled in
        account::Config other = cfg;
        other.account = "NoIdentityHere";
        PagerWindow w2;
        w2.setState(other, check(other));
        QCOMPARE(w2.page(), PagerWindow::SignInPage);
        w2.showSignIn();
        QCOMPARE(w2.signInDialog()->findChild<QComboBox*>("username")->currentText(), QString("NoIdentityHere"));
        QCOMPARE(w2.signInErrorText(), QString("Sign in again to play as NoIdentityHere."));
        QFile::remove(QString::fromStdString(account::identityPath("UiTester")));
    }
    // Sign in ONCE: a computer that holds an account's identity (Logout keeps it) signs back in with no password and no hub call.
    void savedSignInNeedsNoPassword() {
        QVERIFY(account::saveAccount("Saved One", account::Account{Bytes(21, 3), 1, 2}));
        const QString keyTxt = home_.path() + "/.fugue/key.txt";
        {
            QFile f(keyTxt);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("BEGIN KEY Saved One\nsynthetic\n`\nEND KEY\n");
        }
        PagerWindow w;
        account::Config cfg;
        cfg.servers = account::defaultServers();
        w.setState(cfg, check(cfg));  // signed out (after a Logout): no account in pager.json
        w.showSignIn();
        auto* user = w.signInDialog()->findChild<QComboBox*>("username");
        QVERIFY(user->findText("savedone") >= 0);  // offered from this computer's saved sign-ins
        user->setEditText("Saved One");
        QVERIFY2(w.signInDialog()->findChild<QLabel*>("signinnote")->text().contains("no password needed"),
                 qPrintable(w.signInDialog()->findChild<QLabel*>("signinnote")->text()));
        QSignalSpy hub(&w, &PagerWindow::signInRequested);
        QSignalSpy saved(&w, &PagerWindow::savedSignInChosen);
        w.submitSignIn("Saved One", "");
        QCOMPARE(hub.count(), 0);
        QCOMPARE(saved.count(), 1);
        QCOMPARE(saved.at(0).at(0).toString(), QString("Saved One"));
        QVERIFY(!w.signInVisible());
        cfg.account = "Saved One";  // what the launcher does with it
        w.setState(cfg, check(cfg));
        QCOMPARE(w.page(), PagerWindow::ServersPage);
        // typing a password still signs in at BYOND (e.g. after a password change)
        w.submitSignIn("Saved One", "new-password");
        QCOMPARE(hub.count(), 1);
        w.closeSignIn();
        QVERIFY(!w.signInVisible());
        QFile::remove(keyTxt);
        QFile::remove(QString::fromStdString(account::identityPath("Saved One")));
    }
    // One "Sign in automatically when Fugue starts" setting, shared by the Sign in window and Preferences. Off, a saved
    // account is held in the Sign in window until the player confirms it.
    void autoSignInIsOnePreferenceAndHoldsTheAccount() {
        QVERIFY(account::saveAccount("Held One", account::Account{Bytes(21, 4), 1, 2}));
        const QString keyTxt = home_.path() + "/.fugue/key.txt";
        {
            QFile f(keyTxt);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("BEGIN KEY Held One\nsynthetic\n`\nEND KEY\n");
        }
        PagerWindow w;
        account::Config cfg;
        cfg.account = "Held One";
        cfg.servers = account::defaultServers();
        w.setAutoSignIn(false);
        w.setState(cfg, check(cfg));
        w.showPreferences();
        auto* pa = w.preferencesDialog()->findChild<QCheckBox*>("prefsautosignin");
        auto* da = w.signInDialog()->findChild<QCheckBox*>("autosignin");
        QVERIFY(!pa->isChecked() && !da->isChecked());
        QSignalSpy changed(&w, &PagerWindow::autoSignInChanged);
        da->setChecked(true);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.at(0).at(0).toBool(), true);
        QVERIFY(pa->isChecked());
        pa->setChecked(false);
        QCOMPARE(changed.count(), 2);
        QVERIFY(!da->isChecked());
        // what Preferences says about the password, in plain words
        const QString acct = w.preferencesDialog()->findChild<QLabel*>("prefsaccount")->text();
        QVERIFY2(acct.contains("never saves your password") && acct.contains("sign in only once"), qPrintable(acct));
        w.preferencesDialog()->hide();
        // the launcher holds a saved account at start when the setting is off
        w.holdSignIn();
        QCOMPARE(w.page(), PagerWindow::SignInPage);
        QVERIFY(w.signInVisible());
        w.selectBookmark(1);
        QSignalSpy join(&w, &PagerWindow::joinRequested), needed(&w, &PagerWindow::accountNeeded);
        w.joinRow(1);  // held: joining asks first
        QVERIFY(join.count() == 0 && needed.count() == 1);
        QSignalSpy saved(&w, &PagerWindow::savedSignInChosen);
        w.submitSignIn("Held One", "");
        QCOMPARE(saved.count(), 1);
        QCOMPARE(w.page(), PagerWindow::ServersPage);
        QVERIFY(w.joinEnabled());
        QFile::remove(keyTxt);
        QFile::remove(QString::fromStdString(account::identityPath("Held One")));
    }
    void unsupportedControlsAreHidden() {
        PagerWindow w;
        account::Config cfg;
        cfg.servers = account::defaultServers();
        w.setGuestChosen(true);
        w.setState(cfg, check(cfg));
        for (auto n : {"show", "published", "search", "livegames", "live"}) QVERIFY2(!w.findChild<QWidget*>(n), n);
        auto* left = w.findChild<QTabWidget*>("lefttabs");
        QCOMPARE(left->count(), 1);
        QCOMPARE(left->tabText(0), QString("Games"));
        auto* right = w.findChild<QTabWidget*>("right");
        for (int i = 0; i < right->count(); i++) QVERIFY(right->isTabEnabled(i) && right->tabText(i) != "Feed");
        for (QPushButton* b : w.findChildren<QPushButton*>())
            QVERIFY2(b->window() != &w || b->isEnabled() || b->objectName() == "join" ||
                         b->objectName() == "warm",  // both follow the selection
                     qPrintable(b->objectName() + " " + b->text()));
        for (QAction* x : w.gearMenu()->actions()) QVERIFY2(x->isSeparator() || x->isEnabled(), qPrintable(x->text()));
        w.show();
        w.showTab(PagerWindow::LogTab);  // Details has the Setup and Log tabs
        QVERIFY(w.findChild<QPlainTextEdit*>("log")->isVisible());
    }
    void joinIsASignalAndAGuestMayTryAHubServer() {
        PagerWindow w;
        account::Config cfg;
        cfg.servers = account::defaultServers();
        w.setGuestChosen(true);
        w.setState(cfg, check(cfg));
        QCOMPARE(w.page(), PagerWindow::ServersPage);
        QCOMPARE(w.bookmarkCount(), 2);
        // sorted: never-played entries by lowercase name, the hub world before the local server
        w.selectBookmark(0);
        QVERIFY(w.joinEnabled());  // a hub server is not refused to a guest up front
        QVERIFY(w.joinBlockerText().isEmpty());
        w.selectBookmark(1);
        QVERIFY(w.joinEnabled());
        QVERIFY(w.joinBlockerText().isEmpty());
        QSignalSpy spy(&w, &PagerWindow::joinRequested);
        auto joins = w.findChildren<QPushButton*>("join");
        QCOMPARE(joins.size(), 1);  // one Join, on the selected game's tab
        w.selectBookmark(0);
        joins[0]->click();  // a guest joins a hub server too: the world decides whether it takes guests
        QCOMPARE(spy.count(), 1);
        auto hub = std::find_if(cfg.servers.begin(), cfg.servers.end(), [](const account::Server& s) { return s.hub; });
        QVERIFY(hub != cfg.servers.end());
        QCOMPARE(spy.at(0).at(0).toString(), QString::fromStdString(hub->addr));
        QCOMPARE(spy.at(0).at(1).toBool(), true);
        w.selectBookmark(1);
        joins[0]->click();
        QCOMPARE(spy.count(), 2);
        QCOMPARE(spy.at(1).at(0).toString(), QString("127.0.0.1:6000"));
        QCOMPARE(spy.at(1).at(1).toBool(), false);
        w.setClientRunning(true);
        QVERIFY(!w.joinEnabled());
        QCOMPARE(w.statusText(), QString("The game is running."));
        w.joinRow(1);
        QCOMPARE(spy.count(), 2);  // no second join while the game runs
    }
    // Download resources: a signal for the selected game (the caller runs the client's --prefetch pass), blocked like Join while a game runs.
    // While it runs the button reads Cancel download. Join stays usable (the caller stops the download first), and its progress shows in the game tab's note.
    void downloadResourcesIsASignalAndCanBeCancelledOrJoined() {
        PagerWindow w;
        account::Config cfg;
        cfg.servers = account::defaultServers();
        w.setGuestChosen(true);
        w.setState(cfg, check(cfg));
        QSignalSpy warm(&w, &PagerWindow::warmRequested);
        QSignalSpy join(&w, &PagerWindow::joinRequested);
        QSignalSpy cancel(&w, &PagerWindow::warmCancelRequested);
        auto btns = w.findChildren<QPushButton*>("warm");
        QCOMPARE(btns.size(), 1);
        w.selectBookmark(1);
        w.setClientRunning(true);  // a game is running: blocked like Join
        QVERIFY(!w.warmEnabled());
        w.warmRow(1);
        QCOMPARE(warm.count(), 0);
        w.setClientRunning(false);
        QVERIFY(w.warmEnabled());
        QVERIFY2(w.gameNoteText().contains("not downloaded yet"), qPrintable(w.gameNoteText()));
        btns[0]->click();
        QCOMPARE(warm.count(), 1);
        QCOMPARE(warm.at(0).at(0).toString(), QString("127.0.0.1:6000"));
        w.setWarming(true, "Downloading resources: 10 of 983 files");
        QVERIFY(w.warmEnabled());
        QCOMPARE(btns[0]->text(), QString("Cancel download"));
        QVERIFY(w.joinEnabled());
        QCOMPARE(w.gameNoteText(), QString("Downloading resources: 10 of 983 files"));
        btns[0]->click();  // Cancel download: no second download
        QCOMPARE(cancel.count(), 1);
        QCOMPARE(warm.count(), 1);
        w.joinRow(1);  // Join while downloading: the caller stops the download, then joins
        QCOMPARE(join.count(), 1);
        QCOMPARE(warm.count(), 1);
        cfg.markPrefetched(cfg.servers[1]);  // what the caller does on success, then setState
        w.setState(cfg, check(cfg));
        w.setWarming(false, "Resources downloaded: 982 new files (7.1 MiB). Joining now starts with them.");
        QVERIFY(w.joinEnabled() && w.warmEnabled());
        QCOMPARE(btns[0]->text(), QString("Download resources"));
        w.selectBookmark(1);
        QVERIFY2(w.gameNoteText().startsWith("Resources downloaded "), qPrintable(w.gameNoteText()));
    }
    void addServerTakesAddressesAndRefusesPlainly() {
        PagerWindow w;
        account::Config cfg;
        w.setGuestChosen(true);
        w.setState(cfg, check(cfg));
        QSignalSpy spy(&w, &PagerWindow::serverAdded);
        QCOMPARE(
            w.submitAddServer("localhost"),
            QString(
                "That doesn't look like a server address. Type it like example.com:1234 or byond://example.com:1234."));
        // "x.y" is a world key's shape; a plain host missing its port looks the same, so the sentence covers both
        QCOMPARE(w.submitAddServer("example.com"), QString("That needs a port number, like example.com:1234. (BYOND "
                                                           "hub links like Name.World cannot be opened here yet.)"));
        QCOMPARE(w.submitAddServer("byond://Some.World"),
                 QString("That needs a port number, like example.com:1234. (BYOND hub links like Name.World cannot be "
                         "opened here yet.)"));
        QCOMPARE(spy.count(), 0);
        QCOMPARE(w.submitAddServer("byond://Example.com:1234/"), QString());
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toString(), QString("Example.com:1234"));
        QCOMPARE(w.submitAddServer("127.0.0.1:47925"), QString());
        QCOMPARE(spy.at(1).at(0).toString(), QString("127.0.0.1:47925"));
    }
    // An added server is labelled once, by its address.
    void openDreamServersUseAnSs14Account() {
        PagerWindow w;
        account::Config cfg;
        account::Server od;
        od.name = od.addr = "ss14://dream.example:1212";
        cfg.servers = {od};
        Status st = check(cfg);
        st.openDream = "/x/fugue_opendream";
        st.accounts.push_back({AccountKind::Ss14, AccountState::None, {}, {}});
        AccountStatus& ss14 = st.accounts.back();
        w.setState(cfg, st);
        QCOMPARE(w.page(), PagerWindow::SignInPage);  // not signed in to BYOND, and that does not matter here
        w.selectBookmark(0);
        QVERIFY(w.joinEnabled());
        QVERIFY(!w.findChild<QPushButton*>("warm")->isVisibleTo(&w));
        auto* who = w.findChild<QLabel*>("gameaccount");
        auto* button = w.findChild<QPushButton*>("ss14account");
        QCOMPARE(who->text(), QString("Space Station 14 account: not signed in"));
        QSignalSpy join(&w, &PagerWindow::joinRequested), needed(&w, &PagerWindow::accountNeeded),
            out(&w, &PagerWindow::signOutRequested);
        w.joinRow(0);
        QVERIFY(join.count() == 0 && needed.count() == 1);
        ss14.state = AccountState::Guest;
        w.setState(cfg, st);
        QCOMPARE(who->text(), QString("Space Station 14 account: playing as a guest"));
        w.joinRow(0);
        QCOMPARE(join.count(), 1);
        w.setStatus("Cannot reach dream.example.", true);
        bool told = false;  // on the game's own page as well as Home
        auto* pane = w.findChild<QWidget*>("gamepane");
        for (QLabel* l : pane->findChildren<QLabel*>())
            told |= l->text() == "Cannot reach dream.example." && l->isVisibleTo(pane);
        QVERIFY(told);

        button->click();
        QVERIFY(w.signInVisible() && w.signInDialog()->findChild<QWidget*>("ss14page")->isVisible());
        w.signInDialog()->close();

        ss14 = {AccountKind::Ss14, AccountState::SignedIn, "Someone", {}};
        w.setState(cfg, st);
        QCOMPARE(who->text(), QString("Space Station 14 account: Someone"));
        button->click();
        QCOMPARE(out.count(), 1);
        QCOMPARE(out.at(0).at(0).value<AccountKind>(), AccountKind::Ss14);
        st.openDream.clear();
        w.setState(cfg, st);
        QVERIFY(!w.joinEnabled());
        QVERIFY(w.joinBlockerText().contains("OpenDream"));
    }
    // Without the OpenDream program there is BYOND's row alone, and no word of the other account.
    void oneAccountRowWithoutOpenDream() {
        Accounts a(*this);
        for (const char* is : {"none", "guest", "signed in", "ended", "held"}) {
            PagerWindow w;
            a.show(w, is, nullptr);
            w.showTab(PagerWindow::SetupTab);
            w.showPreferences();
            for (int row : {0, 1}) {
                w.selectBookmark(row);
                for (QWidget* x : w.findChildren<QWidget*>()) {
                    QString text = x->toolTip();
                    if (auto* l = qobject_cast<QLabel*>(x)) text += l->text();
                    if (auto* b = qobject_cast<QAbstractButton*>(x)) text += b->text();
                    if (auto* e = qobject_cast<QPlainTextEdit*>(x)) text += e->toPlainText();
                    QVERIFY2(!text.contains("Station"), qPrintable(text));
                }
            }
            QVERIFY(!w.findChild<QWidget*>("ss14accountrow"));
            QVERIFY(w.findChild<QWidget*>("accountrow")->isVisible() && !w.findChild<QWidget*>("service")->isVisible());
            const QStringList want = !qstrcmp(is, "guest")       ? QStringList{"Playing as a guest", "|", "Sign in"}
                                     : !qstrcmp(is, "signed in") ? QStringList{"Row Tester", "|", "Logout"}
                                                                 : kNobody;
            QCOMPARE(said(w, "accountrow"), want);
        }
    }
    void anAccountRowForEach() {
        Accounts a(*this);
        PagerWindow w;
        QSignalSpy guest(&w, &PagerWindow::guestRequested), out(&w, &PagerWindow::signOutRequested);
        const std::pair<const char*, QStringList> ss14[] = {
            {"none", kNobody},
            {"guest", {"Playing as a guest", "|", "Sign in"}},
            {"signed in", {"Someone", "|", "Sign out"}},
            {"ended", {"Someone, sign-in ended", "|", "Sign in"}},
        };
        for (const auto& [is, want] : ss14) {
            a.show(w, "signed in", is);
            QCOMPARE(said(w, "accountrow"), (QStringList{"BYOND", "Row Tester", "|", "Sign out"}));
            QCOMPARE(said(w, "ss14accountrow"), QStringList{"Space Station 14"} + want);
        }
        a.show(w, "none", "none");
        w.findChild<QPushButton*>("ss14guest")->click();
        QCOMPARE(guest.count(), 1);
        QCOMPARE(guest.at(0).at(0).value<AccountKind>(), AccountKind::Ss14);
        QCOMPARE(said(w, "accountrow"), QStringList{"BYOND"} + kNobody);
        w.findChild<QPushButton*>("ss14signinlink")->click();
        QVERIFY(w.signInDialog()->findChild<QWidget*>("ss14page")->isVisible());
        w.signInDialog()->close();
        w.findChild<QPushButton*>("signinlink")->click();
        QVERIFY(w.signInDialog()->findChild<QWidget*>("page")->isVisible());
        w.signInDialog()->close();
        a.show(w, "signed in", "signed in");
        w.findChild<QPushButton*>("ss14account")->click();
        w.findChild<QPushButton*>("account")->click();
        QCOMPARE(out.count(), 2);
        QCOMPARE(out.at(0).at(0).value<AccountKind>(), AccountKind::Ss14);
        QCOMPARE(out.at(1).at(0).value<AccountKind>(), AccountKind::Byond);
        // A sign-in to one leaves the other's row usable.
        for (AccountKind kind : {AccountKind::Byond, AccountKind::Ss14}) {
            w.setSigningIn(true, kind);
            QCOMPARE(w.findChild<QPushButton*>("account")->isEnabled(), kind != AccountKind::Byond);
            QCOMPARE(w.findChild<QPushButton*>("ss14account")->isEnabled(), kind != AccountKind::Ss14);
            w.setSigningIn(false, kind);
        }
    }
    void longNamesStayInTheColumn() {
        Accounts a(*this);
        for (int length : {32, 300}) {
            a.name = std::string(size_t(length), 'W');
            PagerWindow w;
            for (const char* is : {"signed in", "ended"}) {
                a.show(w, "signed in", is);
                QVERIFY(QTest::qWaitForWindowExposed(&w));
                auto* column = w.findChild<QWidget*>("lefttabs");
                QCOMPARE(column->width(), 312);
                for (const char* n : {"account", "ss14account"}) {
                    auto* b = w.findChild<QPushButton*>(n);
                    QVERIFY(b->isVisible() && b->width() >= b->sizeHint().width());
                    QVERIFY(column->rect().contains(QRect(b->mapTo(column, QPoint()), b->size())));
                }
                for (const char* n : {"who", "ss14who"}) {
                    auto* l = w.findChild<QLabel*>(n);
                    QVERIFY(l->toolTip().contains(QString::fromStdString(a.name)) && l->width() < 300);
                }
            }
            for (int row : {0, 1}) {
                w.selectBookmark(row);
                emit w.findChild<QListWidget*>("servers")->itemClicked(nullptr);
                QCoreApplication::processEvents();
                QVERIFY2(w.width() == 940 && w.minimumSizeHint().width() <= 940,
                         qPrintable(QString::number(w.width())));
            }
        }
    }
    // The lock, its reason and Join look at the account that server needs alone.
    void theOtherAccountDoesNotMatter() {
        Accounts a(*this);
        const std::vector<const char*> byond{"none", "guest", "signed in", "ended", "held"},
            ss14{"none", "guest", "signed in", "ended"};
        auto look = [&](int row, const char* byondIs, const char* ss14Is) {
            PagerWindow w;
            a.show(w, byondIs, ss14Is);
            w.signInDialog()->hide();
            w.selectBookmark(row);
            QSignalSpy join(&w, &PagerWindow::joinRequested), needed(&w, &PagerWindow::accountNeeded);
            auto* item = w.findChild<QListWidget*>("servers")->item(row);
            const QStringList out{item->data(Qt::UserRole + 3).toBool() ? "locked" : "open", item->toolTip(),
                                  w.joinBlockerText(), w.joinEnabled() ? "can join" : "cannot"};
            w.joinRow(row);
            return out + QStringList{QString("%1 %2").arg(join.count()).arg(needed.count())};
        };
        for (int row : {0, 1}) {  // BYOND's server, the ss14:// one
            for (const char* own : row ? ss14 : byond) {
                QStringList first;
                for (const char* other : row ? byond : ss14) {
                    const QStringList now = row ? look(row, other, own) : look(row, own, other);
                    if (first.isEmpty()) first = now;
                    QCOMPARE(now, first);
                }
                const bool plays = !qstrcmp(own, "guest") || !qstrcmp(own, "signed in");
                QCOMPARE(first[0], QString(plays ? "open" : "locked"));
                QCOMPARE(first[1].contains('\n') && !first[2].isEmpty(), !plays);
                QCOMPARE(first[3], QString("can join"));
                QCOMPARE(first[4], QString(plays ? "1 0" : "0 1"));
            }
        }
    }
    void aSignInFromTheEnvironmentIsAnAccount() {
        Accounts a(*this);
        qputenv("ROBUST_AUTH_TOKEN", "token");
        const auto unset = qScopeGuard([] { qunsetenv("ROBUST_AUTH_TOKEN"); });
        PagerWindow w;
        for (const char* is : {"none", "ended"}) {
            a.show(w, "none", is);
            QVERIFY(!w.signInVisible());
            w.selectBookmark(1);
            QCOMPARE(w.joinBlockerText(), QString());
            QCOMPARE(w.findChild<QLabel*>("gameaccount")->text(),
                     QString("Space Station 14 account: the one Fugue was started with"));
            w.selectBookmark(0);
            QVERIFY(!w.joinBlockerText().isEmpty());
        }
    }
    void theSignInWindowAtStart() {
        Accounts a(*this);
        for (const char* byond : {"none", "guest", "signed in", "ended", "held"})
            for (const char* ss14 : {(const char*)nullptr, "none", "guest", "signed in", "ended"}) {
                PagerWindow w;
                a.show(w, byond, ss14);
                const bool nobody = !qstrcmp(byond, "none") || !qstrcmp(byond, "ended");  // its identity is gone
                const bool nothing = nobody && (!ss14 || !qstrcmp(ss14, "none"));
                QVERIFY2(w.signInVisible() == (nothing || !qstrcmp(byond, "held")), qPrintable(QString(byond) + ss14));
                if (w.signInVisible()) QVERIFY(w.signInDialog()->findChild<QWidget*>("page")->isVisible());
            }
        // An account named for this run is not held.
        PagerWindow w;
        a.show(w, "signed in", "none");
        w.setAutoSignIn(false);
        w.askAtStart(true);
        QVERIFY(!w.signInVisible() && w.page() == PagerWindow::ServersPage);
    }
    void setupShowsTheSs14Account() {
        Accounts a(*this);
        PagerWindow w;
        const std::pair<const char*, const char*> says[] = {
            {"none", "\u00b7 Space Station 14: not signed in"},
            {"guest", "\u00b7 Space Station 14: playing as a guest"},
            {"signed in", "\u2713 Space Station 14: Someone, signed in"},
            {"ended", "\u2717 Space Station 14: Someone, the sign-in has"}};
        for (const auto& [is, text] : says) {
            a.show(w, "none", is);
            QVERIFY2(w.checklistText().contains(text), qPrintable(w.checklistText()));
        }
    }
    void addedServerIsLabelledOnce() {
        PagerWindow w;
        account::Config cfg;
        cfg.servers = account::defaultServers();
        connect(&w, &PagerWindow::serverAdded, &w,
                [&](const QString& a) {  // as the launcher does: remember, save, redraw
                    account::Server s;
                    s.name = s.addr = a.toStdString();
                    cfg.remember(s);
                    w.setState(cfg, check(cfg));
                });
        w.setGuestChosen(true);
        w.setState(cfg, check(cfg));
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QCOMPARE(w.submitAddServer("byond://127.0.0.1:47925"), QString());
        QCOMPARE(w.bookmarkCount(), 3);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTest::qWait(50);
        auto* view = w.findChild<QListWidget*>("servers");
        QVERIFY(view->viewport()->findChildren<QWidget*>().isEmpty());
        int shown = 0;
        for (int i = 0; i < view->count(); i++) shown += view->item(i)->text() == "127.0.0.1:47925";
        QCOMPARE(shown, 1);
        // the add selected it, and its tab names it once and shows the address once
        QCOMPARE(view->item(view->currentRow())->text(), QString("127.0.0.1:47925"));
    }
    void technicalPartsLiveUnderDetails() {
        PagerWindow w;
        account::Config cfg;
        w.setGuestChosen(true);
        w.setState(cfg, check(cfg));
        w.show();
        QVERIFY(!w.findChild<QPlainTextEdit*>("checklist")->isVisible());
        QVERIFY(!w.findChild<QPlainTextEdit*>("log")->isVisible());
        w.showTab(PagerWindow::SetupTab);
        QVERIFY(w.detailsVisible());
        QVERIFY(w.findChild<QPlainTextEdit*>("checklist")->isVisible());
        w.setDetailsVisible(false);
        QVERIFY(!w.findChild<QPlainTextEdit*>("checklist")->isVisible());
    }
    // ---- the BYOND-shaped window list, game tab, gear menu, Preferences, Clear cache ----
    void doubleClickInTheListJoins() {
        PagerWindow w;
        account::Config cfg;
        cfg.servers = account::defaultServers();
        w.setGuestChosen(true);
        w.setState(cfg, check(cfg));
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* view = w.findChild<QListWidget*>("servers");
        QSignalSpy spy(&w, &PagerWindow::joinRequested);
        // row 0 (a hub server) is blocked for a guest: a double-click does nothing
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, view->visualItemRect(view->item(0)).center());
        QCOMPARE(spy.count(), 0);
        // a single click opens the game's tab, named after it
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->visualItemRect(view->item(1)).center());
        QCOMPARE(w.gameTabTitle(), QString("local server"));
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, view->visualItemRect(view->item(1)).center());
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toString(), QString("127.0.0.1:6000"));
        // closing the game tab returns to Home
        auto* right = w.findChild<QTabWidget*>("right");
        QCOMPARE(right->tabText(right->currentIndex()), QString("local server"));
        emit right->tabCloseRequested(right->currentIndex());
        QCOMPARE(w.gameTabTitle(), QString());
        QCOMPARE(right->currentIndex(), 0);
        QCOMPARE(right->tabText(0), QString("Home"));
    }
    void signedOutCannotJoinUntilSignInOrGuest() {
        PagerWindow w;
        account::Config cfg;
        cfg.servers = account::defaultServers();
        w.setState(cfg, check(cfg));
        QCOMPARE(w.page(), PagerWindow::SignInPage);
        QCOMPARE(w.bookmarkCount(), 2);  // the list is on screen while signed out, as in BYOND
        w.selectBookmark(1);
        QVERIFY(w.joinEnabled() && !w.warmEnabled());  // Join asks for the account
        QSignalSpy spy(&w, &PagerWindow::joinRequested), needed(&w, &PagerWindow::accountNeeded);
        w.joinRow(1);
        QCOMPARE(spy.count(), 0);
        QCOMPARE(needed.count(), 1);
        QCOMPARE(needed.at(0).at(0).toString(), QString("127.0.0.1:6000"));
        QCOMPARE(w.statusText(), QString("Sign in, or choose Play as guest, to join a game."));
        w.findChild<QPushButton*>("guest")->click();
        w.setState(cfg, check(cfg));
        QVERIFY(w.joinEnabled());
    }
    void filterNarrowsTheList() {
        PagerWindow w;
        account::Config cfg;
        cfg.servers = account::defaultServers();
        w.setGuestChosen(true);
        w.setState(cfg, check(cfg));
        QCOMPARE(w.visibleGameCount(), 2);
        w.setFilter("LOCAL SERV");
        QCOMPARE(w.visibleGameCount(), 1);
        w.setFilter("127.0.0");  // the address counts too
        QCOMPARE(w.visibleGameCount(), 1);
        w.setFilter("nothing like it");
        QCOMPARE(w.visibleGameCount(), 0);
        w.setFilter("");
        QCOMPARE(w.visibleGameCount(), 2);
    }
    void gearMenuHasBYONDsItemsAndLogoutSignsOut() {
        PagerWindow w;
        account::Config cfg;
        cfg.account = "MenuTester";
        cfg.servers = account::defaultServers();
        QVERIFY(account::saveAccount(cfg.account, account::Account{Bytes(21, 7), 1, 2}));
        w.setState(cfg, check(cfg));
        QStringList texts;
        for (QAction* x : w.gearMenu()->actions())
            if (!x->isSeparator()) texts << x->text();
        QCOMPARE(texts, QStringList({"About Fugue...", "Open Location...", "Logout", "Preferences...", "Show Resources",
                                     "Stay on Top", "Exit"}));
        for (auto n : {"openfile", "dreamdaemon", "dreammaker", "downloads", "updates"})
            QVERIFY2(!w.menuAction(n), n);  // not built in Fugue
        for (auto n : {"about", "openloc", "logout", "prefs", "resources", "ontop", "exit"})
            QVERIFY2(w.menuAction(n)->isEnabled(), n);
        QCOMPARE(w.menuAction("openloc")->shortcut(), QKeySequence("Ctrl+O"));
        QCOMPARE(w.menuAction("logout")->shortcut(), QKeySequence("Ctrl+L"));
        QCOMPARE(w.menuAction("prefs")->shortcut(), QKeySequence("Ctrl+P"));
        QCOMPARE(w.menuAction("exit")->shortcut(), QKeySequence("Ctrl+Q"));
        QSignalSpy out(&w, &PagerWindow::signOutRequested);
        w.menuAction("logout")->trigger();
        QCOMPARE(out.count(), 1);
        // Logout never deletes the identity (that is Clear cache's job)
        QVERIFY(QFile::exists(QString::fromStdString(account::identityPath("MenuTester"))));
        // a guest's menu offers Sign in instead
        account::Config g;
        g.servers = account::defaultServers();
        w.setGuestChosen(true);
        w.setState(g, check(g));
        QCOMPARE(w.menuAction("logout")->text(), QString("Sign in..."));
        w.menuAction("logout")->trigger();
        QVERIFY(w.signInVisible());  // a guest's "Sign in..." opens the Sign in window and changes nothing else
        QCOMPARE(w.page(), PagerWindow::ServersPage);
        QCOMPARE(out.count(), 1);
        w.signInDialog()->hide();
        // Open Location... = add a server by address
        w.menuAction("openloc")->trigger();
        QVERIFY(!w.findChild<QLineEdit*>("addaddr")->isHidden());
        // Show Resources / Preferences' checkbox = the Details tab
        w.menuAction("resources")->trigger();
        QVERIFY(w.detailsVisible());
    }
    void clearCacheListsWhatGoesAndAsksFirst() {
        PagerWindow w;
        account::Config cfg;
        cfg.account = "CacheTester";
        cfg.servers = account::defaultServers();
        QVERIFY(account::saveAccount(cfg.account, account::Account{Bytes(21, 9), 1, 2}));
        QDir().mkpath(home_.path() + "/.fugue/rsc/ab");
        QFile f(home_.path() + "/.fugue/rsc/ab/abcdef01");
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArray(3000, 'x'));
        f.close();
        w.setState(cfg, check(cfg));
        w.menuAction("prefs")->trigger();
        QVERIFY(w.preferencesDialog() && w.preferencesDialog()->isVisible());
        auto* clear = w.preferencesDialog()->findChild<QPushButton*>("clearcache");
        QVERIFY(clear && clear->isEnabled());
        QVERIFY2(w.preferencesDialog()->findChild<QLabel*>("prefscache")->text().contains("2.9 KiB of game resources"),
                 qPrintable(w.preferencesDialog()->findChild<QLabel*>("prefscache")->text()));
        QString asked;
        bool answer = false;
        w.setConfirmHook([&](const QString&, const QString& text) {
            asked = text;
            return answer;
        });
        QSignalSpy spy(&w, &PagerWindow::clearCacheRequested);
        clear->click();
        QVERIFY2(asked.contains("Saved sign-in for cachetester"), qPrintable(asked));
        QVERIFY2(asked.contains(home_.path() + "/.fugue/identity-cachetester"), qPrintable(asked));
        QVERIFY2(asked.contains("Downloaded game resources — 2.9 KiB"), qPrintable(asked));
        QVERIFY2(asked.contains("Kept: your saved servers and settings"), qPrintable(asked));
        QCOMPARE(spy.count(), 0);  // "No": nothing asked for
        answer = true;
        clear->click();
        QCOMPARE(spy.count(), 1);
        // the Details checkbox in Preferences is the Details tab
        auto* cb = w.preferencesDialog()->findChild<QCheckBox*>("prefsdetails");
        cb->setChecked(true);
        QVERIFY(w.detailsVisible());
        cb->setChecked(false);
        QVERIFY(!w.detailsVisible());
        // while the game runs the cache is in use: no clearing
        w.setClientRunning(true);
        QVERIFY(!clear->isEnabled());
        w.requestClearCache();
        QCOMPARE(spy.count(), 1);
        QDir(home_.path() + "/.fugue/rsc").removeRecursively();
        QFile::remove(home_.path() + "/.fugue/identity-cachetester");
    }
    void checklistMatchesModel() {
        PagerWindow w;
        account::Config cfg;
        cfg.servers = account::defaultServers();
        auto st = check(cfg);
        w.setState(cfg, st);
        std::string want;
        for (auto& l : windowChecklist(st)) want += l + "\n";
        QCOMPARE(w.checklistText().toStdString(), want);
    }
    // No key.txt: the window points at its own Sign in, not at a command-line login.
    // (checklist() keeps the command-line wording.)
    void checklistPointsAtSignIn() {
        account::Config cfg;
        cfg.account = "NoKeyHere";
        cfg.servers = account::defaultServers();
        auto st = check(cfg);
        QVERIFY(st.keyTxtErr.has_value());  // the temp HOME has no key.txt
        std::string go;
        for (auto& l : checklist(st)) go += l + "\n";
        QVERIFY(go.find("fugue-qt pager -login") != std::string::npos);
        QVERIFY(go.find("run `fugue-qt pager -login` once") != std::string::npos);
        PagerWindow w;
        w.setState(cfg, check(cfg));
        QString text = w.checklistText();
        QVERIFY2(!text.contains("fugue-qt pager"), qPrintable(text));
        QVERIFY2(text.contains("\u2717 key.txt: no key.txt found"), qPrintable(text));
        QVERIFY2(text.contains("Sign in once with your BYOND account and Fugue writes it"), qPrintable(text));
        QVERIFY2(text.contains("\u2717 identity: none for NoKeyHere  \u2192 Sign in"), qPrintable(text));
        QCOMPARE(text.count("\n"), go.size() ? int(std::count(go.begin(), go.end(), '\n')) : 0);
    }
    void closingWhileAGameRunsHidesToTheTray() {
        PagerWindow w;
        account::Config cfg;
        cfg.servers = account::defaultServers();
        w.setState(cfg, check(cfg));
        QPixmap px(16, 16);
        px.fill(Qt::blue);
        w.setWindowIcon(QIcon(px));
        w.setTrayHook([] { return true; });
        QSignalSpy quit(&w, &PagerWindow::quitRequested);
        w.show();
        w.setClientRunning(true);
        QSystemTrayIcon* tray = w.trayIcon();
        QVERIFY(tray && tray->isVisible());
        QStringList texts;
        for (QAction* a : tray->contextMenu()->actions())
            if (!a->isSeparator()) texts << a->text();
        QCOMPARE(texts, QStringList({"Open Fugue", "Exit"}));
        QVERIFY(!w.close());
        QVERIFY(w.hiddenToTray());
        QCOMPARE(quit.count(), 0);
        tray->contextMenu()->findChild<QAction*>("trayopen")->trigger();
        QVERIFY(w.isVisible() && !w.hiddenToTray());
        QVERIFY(!w.close());
        // the game ends: the window comes back and the icon goes
        w.setClientRunning(false);
        QVERIFY(w.isVisible());
        QVERIFY(!tray->isVisible());
        QVERIFY(w.close());
        QCOMPARE(quit.count(), 1);
    }
    void withNoTrayClosingMinimizes() {
        PagerWindow w;
        account::Config cfg;
        w.setState(cfg, check(cfg));
        w.setTrayHook([] { return false; });
        QSignalSpy quit(&w, &PagerWindow::quitRequested);
        w.show();
        w.setClientRunning(true);
        QVERIFY(!w.trayIcon());
        QVERIFY(!w.close());
        QVERIFY(w.isMinimized());
        QCOMPARE(quit.count(), 0);
        w.setClientRunning(false);
        QVERIFY(!w.isMinimized() && w.isVisible());
    }
    void exitAsksBeforeEndingAGame() {
        PagerWindow w;
        account::Config cfg;
        w.setState(cfg, check(cfg));
        QPixmap px(16, 16);
        px.fill(Qt::blue);
        w.setWindowIcon(QIcon(px));
        w.setTrayHook([] { return true; });
        int asked = 0;
        bool answer = false;
        w.setConfirmHook([&](const QString&, const QString& text) {
            asked++;
            return answer && text.contains("closes the game");
        });
        QSignalSpy quit(&w, &PagerWindow::quitRequested);
        w.menuAction("exit")->trigger();
        QCOMPARE(asked, 0);
        QCOMPARE(quit.count(), 1);
        w.setClientRunning(true);
        w.menuAction("exit")->trigger();
        QCOMPARE(asked, 1);
        QCOMPARE(quit.count(), 1);
        answer = true;
        w.trayIcon()->contextMenu()->findChild<QAction*>("trayexit")->trigger();
        QCOMPARE(asked, 2);
        QCOMPARE(quit.count(), 2);
    }
    void theTrayNoticeAppearsOnce() {
        PagerWindow w;
        account::Config cfg;
        w.setState(cfg, check(cfg));
        w.setTrayHook([] { return true; });
        int notices = 0;
        w.setNoticeHook([&](const QString& title, const QString&) {
            notices++;
            QCOMPARE(title, QString("Fugue is still running"));
        });
        w.show();
        w.setClientRunning(true);
        for (int i = 0; i < 3; i++) {
            QVERIFY(!w.close());
            QVERIFY(w.hiddenToTray());
            w.showPager();
        }
        QCOMPARE(notices, 1);
    }
    void theWindowComesBackWhenTheTrayGoes() {
        PagerWindow w;
        account::Config cfg;
        w.setState(cfg, check(cfg));
        bool tray = true;
        w.setTrayHook([&] { return tray; });
        w.setNoticeHook([](const QString&, const QString&) {});
        w.show();
        w.setClientRunning(true);
        QVERIFY(!w.close());
        QVERIFY(w.hiddenToTray());
        tray = false;
        QTRY_VERIFY_WITH_TIMEOUT(w.isVisible(), 5000);
        QVERIFY(!w.hiddenToTray());
    }
    void aSecondPagerHandsOverItsLink() {
        QTemporaryDir dir;
        const QString name = dir.path() + "/pager";
        QStringList got;
        InstanceServer first([&](const QString& link) { got << link; });
        QVERIFY(first.listen(name));
        InstanceServer second([](const QString&) { QFAIL("the running pager keeps the channel"); });
        QVERIFY(!second.listen(name));
        auto forward = [&](const QString& link) {
            auto f = std::async(std::launch::async, [&] { return forwardToRunning(name, link); });
            while (f.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                QCoreApplication::processEvents();
            return f.get();
        };
        QVERIFY(forward("byond://127.0.0.1:53321"));
        QVERIFY(forward(""));
        QTRY_COMPARE(got, QStringList({"byond://127.0.0.1:53321", ""}));
        // How a game ended that ran without it.
        QStringList ended;
        first.onGameEnded([&](const QString& addr, const GameEnd& end) {
            ended << addr + " " + QString::number(end.code) + " " + QString::fromStdString(end.said) +
                         (end.guest ? "(guest)" : "");
        });
        const std::string long_(8000, 'x');
        for (const auto& [code, said] :
             {std::pair<int, std::string>{13, "two\nlines \xe2\x80\xa6"}, {-1, ""}, {1, long_}}) {
            auto f = std::async(std::launch::async, [&] {
                return reportToRunning(name, "ss14://127.0.0.1:1212", {code, false, said, code < 0});
            });
            while (f.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                QCoreApplication::processEvents();
            QVERIFY(f.get());
        }
        const QString at = "ss14://127.0.0.1:1212 ";
        QTRY_COMPARE(ended, QStringList({at + "13 two\nlines \u2026", at + "-1 (guest)",
                                         at + "1 " + QString::fromStdString(long_)}));
        QCOMPARE(got.size(), 2);
        QVERIFY(!reportToRunning(dir.path() + "/nobody", "ss14://127.0.0.1:1212", {13, false, {}}, 500));
        QVERIFY(!forwardToRunning(dir.path() + "/nobody", "", 500));
    }
    // One that hangs: its socket takes connections, and nobody reads them. The waits of one start add up to one limit.
    void aPagerThatHangsIsWaitedForOnce() {
        QTemporaryDir dir;
        const QString name = dir.path() + "/pager";
        QStringList got;
        InstanceServer hangs([&](const QString& link) { got << link; });
        QVERIFY(hangs.listen(name));
        RunningPager running(name, 1000);
        QElapsedTimer t;
        t.start();
        QVERIFY(!running.forward("byond://127.0.0.1:1", 300));
        const qint64 first = t.elapsed();
        QVERIFY2(first >= 290 && first < 900, qPrintable(QString::number(first)));
        QVERIFY(!running.forward("byond://127.0.0.1:1"));
        const qint64 second = t.elapsed();
        QVERIFY2(second >= 990, qPrintable(QString::number(second)));
        QVERIFY(!running.report("ss14://127.0.0.1:1212", {}));
        QVERIFY(!running.forward(""));
        QVERIFY2(t.elapsed() < 1900, qPrintable(QString::number(t.elapsed())));
        // Without a pager there is no wait, and the next question still has its time.
        RunningPager later(dir.path() + "/later");
        QVERIFY(!later.forward("", 3000));
        InstanceServer s([&](const QString& link) { got << link; });
        QVERIFY(s.listen(dir.path() + "/later"));
        auto f = std::async(std::launch::async, [&] { return later.forward("byond://127.0.0.1:2"); });
        while (f.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) QCoreApplication::processEvents();
        QVERIFY(f.get());
        QTRY_VERIFY(got.contains("byond://127.0.0.1:2"));
    }
    // Several that start at the same moment, each on a thread of its own as a stand-in for a process.
    void onlyOneGetsTheName() {
        for (int round = 0; round < 20; round++) {
            QTemporaryDir dir;
            const QString name = dir.path() + "/pager";
            std::atomic<int> ready = 0, listening = 0;
            std::vector<std::unique_ptr<QThread>> all;
            for (int i = 0; i < 4; i++) {
                all.emplace_back(QThread::create([&] {
                    InstanceServer s([](const QString&) {});
                    for (ready++; ready < 4;) std::this_thread::yield();
                    if (!s.listen(name)) return void(ready++);
                    listening++;
                    for (ready++; ready < 8;) QThread::msleep(1);  // stays until all have tried
                }));
                all.back()->start();
            }
            for (auto& t : all) QVERIFY(t->wait(30000));
            QCOMPARE(listening.load(), 1);
        }
    }
#ifdef __linux__
    void whichDisplayAnswers_data() {
        QTest::addColumn<QByteArray>("x");
        QTest::addColumn<QByteArray>("wayland");
        QTest::addColumn<QByteArray>("platform");
        QTest::addColumn<bool>("answers");
        const QByteArray none, dead = ":4077", tcp = "127.0.0.1:4077.0";  // no such ports
        QTest::newRow("dead") << dead << none << none << false;
        QTest::newRow("dead, by its host") << tcp << none << none << false;
        QTest::newRow("a host named unix") << QByteArray("unix:4077") << none << none << false;
        QTest::newRow("no display at all") << QByteArray("nonsense") << none << none << false;
        QTest::newRow("no display at all, wayland") << QByteArray("nonsense") << QByteArray("here") << none << true;
        QTest::newRow("dead, xcb named") << dead << none << QByteArray("xcb") << false;
        QTest::newRow("both dead") << dead << QByteArray("nobody") << none << false;
        QTest::newRow("wayland") << dead << QByteArray("here") << none << true;
        QTest::newRow("wayland, xcb named") << dead << QByteArray("here") << QByteArray("xcb") << false;
        QTest::newRow("offscreen") << dead << none << QByteArray("offscreen") << true;
        QTest::newRow("a form this does not know") << QByteArray("/tmp/launch/x:0") << none << none << true;
    }
    void whichDisplayAnswers() {
        QFETCH(QByteArray, x);
        QFETCH(QByteArray, wayland);
        QFETCH(QByteArray, platform);
        QFETCH(bool, answers);
        QTemporaryDir dir;
        QLocalServer here;
        QVERIFY(here.listen(dir.path() + "/here"));
        std::map<const char*, QByteArray> was;
        const auto set = [](const char* v, const QByteArray& to) { to.isEmpty() ? qunsetenv(v) : qputenv(v, to); };
        for (const auto& [v, to] :
             std::initializer_list<std::pair<const char*, QByteArray>>{{"DISPLAY", x},
                                                                       {"WAYLAND_DISPLAY", wayland},
                                                                       {"QT_QPA_PLATFORM", platform},
                                                                       {"XDG_RUNTIME_DIR", dir.path().toUtf8()},
                                                                       { "WAYLAND_SOCKET",
                                                                         {} }}) {
            was[v] = qgetenv(v);
            set(v, to);
        }
        const auto back = qScopeGuard([&] {
            for (const auto& [v, to] : was) set(v, to);
        });
        QString name;
        QVERIFY(displayNamed());
        QCOMPARE(displayAnswers(&name), answers);
        if (!answers) QCOMPARE(name, QString::fromUtf8(x));
    }
#endif
#ifndef WIN32
    void aDeadPagersSocketIsReplaced() {
        QTemporaryDir dir;
        const QString name = dir.path() + "/pager";
        int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::snprintf(a.sun_path, sizeof a.sun_path, "%s", name.toUtf8().constData());
        QCOMPARE(::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a), 0);
        ::close(fd);  // the file stays, as after a crash
        QVERIFY(QFile::exists(name));
        QVERIFY(!forwardToRunning(name, "", 500));
        QStringList got;
        InstanceServer s([&](const QString& link) { got << link; });
        QVERIFY(s.listen(name));
        auto f = std::async(std::launch::async, [&] { return forwardToRunning(name, "byond://127.0.0.1:53322"); });
        while (f.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) QCoreApplication::processEvents();
        QVERIFY(f.get());
        QTRY_COMPARE(got, QStringList({"byond://127.0.0.1:53322"}));
    }
#endif
    // last: a quit event leaves QCoreApplication's quit flag set for any later event loop
    void aQuitFromThePlatform() {
        for (bool tray : {true, false}) {
            PagerWindow w;
            account::Config cfg;
            w.setState(cfg, check(cfg));
            w.setTrayHook([tray] { return tray; });
            w.setNoticeHook([](const QString&, const QString&) { QFAIL("no notice while quitting"); });
            int asked = 0;
            bool answer = false;
            w.setConfirmHook([&](const QString&, const QString&) {
                asked++;
                return answer;
            });
            w.show();
            w.setClientRunning(true);
            QEvent quit(QEvent::Quit);
#ifdef Q_OS_MACOS
            // Cmd+Q or the Dock's Quit: asks like Exit
            QCoreApplication::sendEvent(qApp, &quit);
            QVERIFY(!quit.isAccepted());
            QCOMPARE(asked, 1);
            QVERIFY(w.isVisible());
            answer = true;
            quit.setAccepted(true);
            QCoreApplication::sendEvent(qApp, &quit);
            QCOMPARE(asked, 2);
#else
            // the session ending: never refused, never asked
            QCoreApplication::sendEvent(qApp, &quit);
            QCOMPARE(asked, 0);
#endif
            QVERIFY(quit.isAccepted());
            QVERIFY(!w.isVisible());
        }
    }
};
FUGUE_TEST_MAIN(PagerUi)
#include "pager_ui_test.moc"
