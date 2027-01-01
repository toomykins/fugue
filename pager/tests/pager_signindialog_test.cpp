// pager_signindialog: the Sign in window for both accounts, and the join that waits for one. The OpenDream program and the
// game are stubs; the pager's own functions do the rest.
#include <QAbstractButton>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QtTest>
#include "account/store.h"
#include "pager/launch.h"
#include "pager/model.h"
#include "pager/opendream.h"
#include "pager/ui/accountcontrol.h"
#include "pager/ui/pagerwindow.h"
#include "platform/file.h"
#include "tests/testmain.h"

using namespace fugue;
using namespace fugue::pager;

namespace {
constexpr const char* kPassword = "secret-word";
constexpr const char* kHandedOver = "handed-over-token";
constexpr const char* kSs14 = "ss14://127.0.0.1:1212";
constexpr const char* kOther = "ss14://127.0.0.1:1313";
constexpr const char* kByond = "127.0.0.1:7777";

// Password as above; `careful` also needs the code 123456. A join ends with the code in $HOME/exit, and with 13 the saved
// sign-in has ended. With the file $HOME/slow signing in and out take their time, and with $HOME/down a sign-out cannot
// reach the service.
constexpr const char* kHelper =
    "#!/bin/sh\n"
    "[ \"$1\" = opendream ] && shift\n"
    "echo \"$*\" >> \"$HOME/helper.args\"\n"
    "env >> \"$HOME/helper.env\"\n"
    "case \"$1\" in\n"
    "--join) echo \"$2\" >> \"$HOME/joins\"; while [ -e \"$HOME/wait\" ]; do sleep 0.05; done; code=$(cat "
    "\"$HOME/exit\" 2>/dev/null || echo 0)\n"
    "  a=\"$4/ss14-account\"; [ $code = 13 ] && [ -e \"$a\" ] && sed -i.old '4s/.*/2020-01-01T00:00:00Z/' \"$a\"\n"
    "  [ $code = crash ] && kill -PIPE $$; exit $code ;;\n"
    "sign-out) [ -e \"$HOME/slow\" ] && sleep 0.4; rm -f \"$3/ss14-account\"; [ -e \"$HOME/slow\" ] && sleep 0.4\n"
    "  [ -e \"$HOME/down\" ] && { echo 'fugue_opendream: cannot reach 127.0.0.1'; exit 1; }; exit 0 ;;\n"
    "esac\n"
    "read -r pw; read -r code\n"
    "[ -e \"$HOME/slow\" ] && sleep 0.6\n"
    "[ \"$pw\" = secret-word ] || { echo \"fugue_opendream: Invalid login credentials\"; exit 1; }\n"
    "if [ \"$5\" = careful ] && [ \"$6 $7 $code\" != \"--code - 123456\" ]; then\n"
    "  [ \"$6\" = --code ] && exit 12; exit 11\n"
    "fi\n"
    "mkdir -p \"$3\"\n"
    "printf 'http://127.0.0.1:1/\\n%s\\nid\\n2999-01-01T00:00:00Z\\ntoken\\n' \"$5\" > \"$3/ss14-account\"\n"
    "[ -e \"$HOME/olddown\" ] && printf 'old-account 2031-02-03T00:00:00Z\\nfugue_opendream: cannot reach "
    "127.0.0.1\\n'\n"
    "exit 0\n";
constexpr const char* kGame =
    "#!/bin/sh\necho byond >> \"$HOME/joins\"\nexit \"$(cat \"$HOME/exit\" 2>/dev/null || echo 0)\"\n";

#ifndef WIN32
// The window with its accounts, and joins as app/launcher.cpp runs them.
struct Launcher {
    PagerWindow window;
    account::Config cfg = *account::loadConfig();
    QStringList ended;
    AccountControl accounts{window,
                            cfg,
                            {cfg.keytxt, "127.0.0.1:1", openDreamHelper({})},
                            [this] { return check(cfg); },
                            [this] { QVERIFY(account::saveConfig(cfg)); },
                            [this] { refresh(); }};
    int refreshed = 0;
    void refresh() {
        refreshed++;
        window.setState(cfg, check(cfg));
    }
    Launcher() {
        window.setGuestChosen(cfg.account.empty() && guestRemembered());
        refresh();
        QObject::connect(&window, &PagerWindow::joinRequested, &window, [this](const QString& addr, bool hub) {
            account::Server srv;
            srv.addr = addr.toStdString(), srv.hub = hub;
            if (const int i = cfg.find(srv.addr); i >= 0) srv = cfg.servers[size_t(i)];
            const Status st = check(cfg);
            if (accounts.holdJoin(st, srv) || blocker(st, srv)) return;
            accounts.joinStarts();
            std::vector<std::string> argv;
            std::string err;
            QVERIFY2(buildCommand(cfg, srv, {}, {}, &argv, &err), err.c_str());
            QStringList args;
            for (const auto& a : argv) args << QString::fromStdString(a);
            auto* p = new QProcess(&window);
            p->setProcessEnvironment(childEnvironment(accountFor(srv.addr)));
            QObject::connect(p, &QProcess::finished, &window,
                             [this, srv, guest = joinsAsGuest(st, srv)](int code, QProcess::ExitStatus es) {
                                 window.setClientRunning(false);
                                 refresh();
                                 accounts.gameEnded(check(cfg), srv,
                                                    {es == QProcess::NormalExit ? code : -1, false, {}, guest});
                                 ended << QString::fromStdString(srv.addr);
                             });
            window.setClientRunning(true);
            p->start(args.takeFirst(), args);
        });
        QObject::connect(&window, &PagerWindow::clearCacheRequested, &accounts, &AccountControl::clearCache);
        window.setConfirmHook([this](const QString&, const QString& text) {
            asked = text;
            return true;
        });
        window.show();
    }
    QString asked;  // what Clear cache asked before it started
    ~Launcher() {
        for (auto* p : window.findChildren<QProcess*>()) {  // a failed test can leave one
            p->disconnect();
            p->kill();
            p->waitForFinished();
        }
    }
    template <class T>
    T* in(const char* name) {
        return window.signInDialog()->findChild<T*>(name);
    }
    void press(const char* name) { in<QAbstractButton>(name)->click(); }
    bool asks() const { return window.signInVisible(); }
    QString error() { return in<QLabel>("ss14signinmsg")->isHidden() ? "" : in<QLabel>("ss14signinmsg")->text(); }
    void ss14(const QString& name, const QString& password, const QString& code = {}) {
        in<QLineEdit>("ss14username")->setText(name);
        in<QLineEdit>("ss14password")->setText(password);
        if (!code.isEmpty()) in<QLineEdit>("ss14code")->setText(code);
        press("ss14signin");
    }
    bool busy() const { return window.signingIn(); }
    bool noSecrets() {
        for (QLineEdit* e : window.signInDialog()->findChildren<QLineEdit*>())
            if ((e->objectName().contains("password") || e->objectName().contains("code")) && !e->text().isEmpty())
                return false;
        return true;
    }
    int rowOf(const QString& addr) const {
        for (int i = 0; i < int(cfg.servers.size()); i++)
            if (cfg.sorted()[size_t(i)].addr == addr.toStdString()) return i;
        qFatal("no such server");
    }
    void join(const char* addr) { window.joinRow(rowOf(addr)); }
    // As a player does it: "button", "double click", "menu" or "link".
    void joinBy(const QString& how, const QString& addr) {
        auto* list = window.findChild<QListWidget*>("servers");
        QListWidgetItem* it = list->item(rowOf(addr));
        const QPoint at = list->visualItemRect(it).center();
        if (how == "link") return emit window.joinRequested(addr, false, {});
        if (how == "menu") {
            QTimer::singleShot(50, &window, [] {
                auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                QVERIFY(m && m->actions().first()->text() == "Join");
                m->setActiveAction(m->actions().first());
                QTest::keyClick(m, Qt::Key_Return);
            });
            return emit list->customContextMenuRequested(at);
        }
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, at);
        if (how == "button") return window.findChild<QPushButton*>("join")->click();
        QTest::mouseDClick(list->viewport(), Qt::LeftButton, {}, at);
    }
    // What the account's row says, buttons that cannot be pressed in brackets.
    QString row(const char* name) {
        QStringList out;
        for (QWidget* w : window.findChild<QWidget*>(name)->findChildren<QWidget*>()) {
            if (!w->isVisible()) continue;
            if (auto* a = qobject_cast<QLabel*>(w); a && !a->text().isEmpty()) out << a->text();
            if (auto* a = qobject_cast<QAbstractButton*>(w))
                out << (a->isEnabled() ? a->text() : "(" + a->text() + ")");
        }
        return out.join(' ');
    }
};
#endif
}  // namespace

class PagerSignInDialog : public QObject {
    Q_OBJECT
#ifndef WIN32
    std::unique_ptr<QTemporaryDir> home_;

    QString at(const QString& rel) const { return home_->path() + "/" + rel; }
    QByteArray get(const QString& rel) const {
        QFile f(at(rel));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }
    void put(const QString& rel, const QByteArray& text, bool program = false) {
        QDir().mkpath(QFileInfo(at(rel)).path());
        QFile f(at(rel));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(text);
        f.close();
        if (program) QCOMPARE(platform::chmod(at(rel).toUtf8().constData(), 0755), 0);
    }
    void putAccount(const char* end) {
        put(".fugue/opendream/ss14-account", QByteArray("http://127.0.0.1:1/\nSomeone\nid\n") + end + "\ntoken\n");
    }
    void putState(AccountKind kind, const QString& is) {
        if (is == "guest") QVERIFY(rememberGuest(true, nullptr, kind));
        if (is == "none" || is == "guest") return;
        if (kind == AccountKind::Ss14)
            return putAccount(is == "ended" ? "2020-01-01T00:00:00Z" : "2999-01-01T00:00:00Z");
        account::Config cfg = *account::loadConfig();
        cfg.account = is == "ended" ? "Not Here" : "Some Key";
        QVERIFY(account::saveConfig(cfg));
    }
    int joins() const { return int(get("joins").count('\n')); }
    // Long enough for a join that must not come.
    void nothingStarts(int before) {
        QTest::qWait(250);
        QCOMPARE(joins(), before);
    }

private slots:
    void init() {
        home_ = std::make_unique<QTemporaryDir>();
        QVERIFY(home_->isValid());
        qputenv("HOME", home_->path().toUtf8());
        for (auto v : {"FUGUE_PAGER_CONFIG", "FUGUE_IDENTITY", "FUGUE_KEYTXT", "FUGUE_BYOND_SID", "XDG_STATE_HOME",
                       "ROBUST_AUTH_TOKEN"})
            qunsetenv(v);
        qputenv("FUGUE_SS14_AUTH", "http://127.0.0.1:1/");
        put("bin/helper", kHelper, true);
        put("bin/game", kGame, true);
        qputenv("FUGUE_OPENDREAM", at("bin/helper").toUtf8());
        qputenv("FUGUE_CLIENT", at("bin/game").toUtf8());
        put(".fugue/pager.json",
            "{\"account\":\"\",\"colour\":\"red\",\"servers\":[{\"name\":\"a\",\"addr\":\"ss14://127.0.0.1:1212\"},"
            "{\"name\":\"b\",\"addr\":\"ss14://127.0.0.1:1313\"},{\"name\":\"c\",\"addr\":\"127.0.0.1:7777\"}]}");
        put(".byond/cfg/key.txt", "BEGIN KEY Some Key\nline\n`\nEND KEY\n");
        QVERIFY(account::saveAccount("Some Key", {Bytes(21, 1), 1, 2}));
    }

    void eachPageHasItsOwnFields() {
        Launcher l;
        const QStringList byond{"username", "password", "signinnote", "autosignin", "dlgguest", "signin"},
            ss14{"ss14username", "ss14password", "ss14signinnote", "ss14havecode", "ss14dlgguest", "ss14signin"};
        auto shown = [&](const QStringList& names) {
            int n = 0;
            for (const QString& s : names) n += l.window.signInDialog()->findChild<QWidget*>(s)->isVisible();
            return n;
        };
        l.window.showSignIn(AccountKind::Ss14, "Because.");
        QCOMPARE(shown(ss14), int(ss14.size()));
        QCOMPARE(shown(byond), 0);
        QCOMPARE(l.error(), QString("Because."));
        QVERIFY(!l.in<QLineEdit>("ss14code")->isVisible());
        QVERIFY(l.in<QLabel>("ss14getaccount")->text().contains("account.spacestation14.com"));
        QVERIFY(l.in<QPushButton>("ss14choice")->isVisible() && l.in<QPushButton>("ss14choice")->isChecked());
        l.window.showSignIn(AccountKind::Byond);
        QCOMPARE(shown(byond), int(byond.size()));
        QCOMPARE(shown(ss14), 0);
        // The choice, with the keyboard.
        l.window.signInDialog()->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(l.window.signInDialog()));
        l.in<QPushButton>("choice")->setFocus();
        QTest::keyClick(l.in<QPushButton>("choice"), Qt::Key_Right);
        QCOMPARE(shown(ss14), int(ss14.size()));
        QVERIFY(l.in<QPushButton>("ss14signin")->isDefault() && !l.in<QPushButton>("signin")->isDefault());
        QTest::keyClick(l.in<QPushButton>("ss14choice"), Qt::Key_Left);
        QCOMPARE(shown(byond), int(byond.size()));
        QTest::keyClick(l.in<QPushButton>("ss14choice"), Qt::Key_Space);
        QCOMPARE(shown(ss14), int(ss14.size()));
    }
    void withoutTheProgramItIsAsBefore() {
        qunsetenv("FUGUE_OPENDREAM");
        Launcher l;
        l.window.showSignIn();
        QVERIFY(!l.in<QWidget>("accountchoice")->isVisible());
        for (QWidget* w : l.window.signInDialog()->findChildren<QWidget*>()) {
            QString text = w->toolTip();
            if (auto* a = qobject_cast<QLabel*>(w)) text += a->text();
            if (auto* a = qobject_cast<QAbstractButton*>(w)) text += a->text();
            if (auto* a = qobject_cast<QLineEdit*>(w)) text += a->placeholderText();
            QVERIFY2(!text.contains("14") && !text.contains("OpenDream"), qPrintable(text));
        }
    }
    void enterGoesToThePasswordThenSignsIn() {
        Launcher l;
        l.window.showSignIn(AccountKind::Ss14);
        QWidget* d = l.window.signInDialog();
        QCOMPARE(d->focusWidget(), l.in<QLineEdit>("ss14username"));
        QTest::keyClicks(d->focusWidget(), "Someone");
        QTest::keyClick(d->focusWidget(), Qt::Key_Return);
        QCOMPARE(d->focusWidget(), l.in<QLineEdit>("ss14password"));
        QCOMPARE(l.error(), QString());
        QTest::keyClicks(d->focusWidget(), kPassword);
        QTest::keyClick(d->focusWidget(), Qt::Key_Return);
        QVERIFY(l.busy());
        QTRY_VERIFY(!l.asks());
        QCOMPARE(get("helper.args").count("sign-in"), 1);
        // BYOND's field is a combo box.
        l.window.showSignIn();
        l.in<QComboBox>("username")->setEditText("");
        l.in<QComboBox>("username")->setFocus();
        QTest::keyClicks(l.in<QComboBox>("username"), "Nobody");
        QTest::keyClick(l.in<QComboBox>("username"), Qt::Key_Return);
        QCOMPARE(d->focusWidget(), l.in<QLineEdit>("password"));
        QCOMPARE(l.window.signInErrorText(), QString());
    }

    void theCodeIsAskedForWhenNeeded() {
        Launcher l;
        l.window.showSignIn(AccountKind::Ss14);
        l.ss14("careful", "wrong");
        QTRY_COMPARE(l.error(), QString("Invalid login credentials."));
        QVERIFY(l.asks() && l.noSecrets() && !l.in<QLineEdit>("ss14code")->isVisible());
        l.ss14("careful", kPassword);
        QTRY_VERIFY(l.in<QLineEdit>("ss14code")->isVisible());
        QCOMPARE(l.window.signInDialog()->focusWidget(), l.in<QLineEdit>("ss14code"));
        QCOMPARE(l.error(), QString("This account needs a two-factor code."));
        QVERIFY(l.window.findChild<QPushButton*>("ss14signinlink")->isEnabled());  // no attempt runs now
        QCOMPARE(l.in<QLineEdit>("ss14password")->text(), QString(kPassword));
        l.press("ss14signin");  // still without one: not sent
        QVERIFY(!l.busy());
        l.in<QLineEdit>("ss14code")->setText("000 000");
        l.press("ss14signin");
        QTRY_VERIFY(l.error().contains("wrong or too old"));
        QVERIFY(l.noSecrets());  // the password stays for one more attempt only
        l.ss14("careful", kPassword, "123 456");
        QTRY_VERIFY(!l.asks());
        QCOMPARE(ss14AccountName(), std::string("careful"));
        QVERIFY(l.noSecrets());
        // By hand, before it is asked for.
        l.window.showSignIn(AccountKind::Ss14);
        QVERIFY(!l.in<QLineEdit>("ss14code")->isVisible());
        l.press("ss14havecode");
        QCOMPARE(l.window.signInDialog()->focusWidget(), l.in<QLineEdit>("ss14code"));
        l.ss14("careful", kPassword, "123456");
        QTRY_VERIFY(!l.asks());
        QCOMPARE(get("helper.args").count("sign-in"), 5);
    }
    void secretsLeaveTheFields() {
        Launcher l;
        auto fill = [&] {
            if (!l.asks()) l.window.showSignIn(AccountKind::Ss14);
            l.press("ss14havecode");
            for (const char* f : {"ss14password", "ss14code", "password"}) l.in<QLineEdit>(f)->setText("x");
            QVERIFY(!l.noSecrets());
        };
        fill();
        l.press("ss14signincancel");
        QVERIFY(!l.asks() && l.noSecrets());
        fill();
        l.window.signInDialog()->close();
        QVERIFY(!l.asks() && l.noSecrets());
        fill();
        l.press("choice");
        QVERIFY(l.asks() && l.noSecrets());
    }
    void whileAnAttemptRuns() {
        put("slow", "");
        Launcher l;
        l.window.showSignIn(AccountKind::Ss14);
        l.ss14("Someone", "wrong");
        QVERIFY(l.busy());
        for (const char* n : {"choice", "ss14choice", "ss14signin", "ss14dlgguest"})
            QVERIFY2(!l.in<QPushButton>(n)->isEnabled(), n);
        QVERIFY(!l.in<QLineEdit>("ss14password")->isEnabled());
        QVERIFY(l.window.findChild<QPushButton*>("guest")->isEnabled());  // BYOND's row
        l.window.showSignIn(AccountKind::Byond);                          // not now
        QVERIFY(l.in<QPushButton>("ss14signin")->isVisible());
        l.window.signInDialog()->close();
        QVERIFY(!l.asks());
        QTRY_VERIFY(l.asks());  // it comes back with the error
        QCOMPARE(l.error(), QString("Invalid login credentials."));
        QVERIFY(l.in<QPushButton>("choice")->isEnabled() && l.noSecrets());
        // The other page has an error of its own.
        l.press("choice");
        QVERIFY(l.window.signInErrorText().isEmpty());
    }

    void theAccountsLeaveEachOtherAlone() {
        const auto byondFiles = [&] {
            return get(".fugue/pager.json") + "|" + get(".fugue/identity-somekey") + "|" + get(".byond/cfg/key.txt") +
                   "|" + get(".fugue/qt/pager-guest");
        };
        const auto ss14Files = [&] {
            return get(".fugue/opendream/ss14-account") + "|" + get(".fugue/qt/pager-guest-ss14");
        };
        put(".fugue/pager.json",
            "{ \"servers\":[{\"addr\":\"127.0.0.1:7777\",\"name\":\"c\"}], \"colour\":\"red\",\"account\":\"Some "
            "Key\"}");
        const QByteArray before = byondFiles();
        {
            Launcher l;
            l.window.setAutoSignIn(false);
            l.window.holdSignIn();
            QCOMPARE(l.window.page(), PagerWindow::SignInPage);
            const auto same = [&] {
                return byondFiles() == before && l.window.page() == PagerWindow::SignInPage &&
                       !l.window.autoSignInChecked();
            };
            l.window.showSignIn(AccountKind::Ss14);
            l.ss14("Someone", kPassword);
            QTRY_VERIFY(!l.asks());
            QCOMPARE(ss14AccountName(), std::string("Someone"));
            QVERIFY(same());
            l.window.showSignIn(AccountKind::Ss14);
            QVERIFY(!l.in<QPushButton>("ss14dlgguest")->isEnabled());  // it would not be a guest
            QVERIFY(l.in<QLabel>("ss14signinnote")->text().contains("signed in as Someone"));
            emit l.window.signOutRequested(AccountKind::Ss14);
            QTRY_VERIFY(ss14AccountName().empty());
            QTRY_VERIFY(l.in<QPushButton>("ss14dlgguest")->isEnabled());
            QVERIFY(same());
            l.press("ss14dlgguest");
            QVERIFY(!l.asks() && guestRemembered(AccountKind::Ss14));
            QVERIFY(same());
        }
        // The other way round, with an account and with a guest choice.
        for (bool guest : {false, true}) {
            guest ? void(QFile::remove(at(".fugue/opendream/ss14-account"))) : putAccount("2999-01-01T00:00:00Z");
            QVERIFY(rememberGuest(guest, nullptr, AccountKind::Ss14));
            const QByteArray ss14 = ss14Files();
            Launcher l;
            l.window.submitSignIn("Some Key", "pw");  // no hub answers
            QTRY_VERIFY(!l.window.signInErrorText().isEmpty());
            QCOMPARE(ss14Files(), ss14);
            l.window.submitSignIn("Some Key", "");
            QCOMPARE(l.cfg.account, std::string("Some Key"));
            QCOMPARE(ss14Files(), ss14);
            emit l.window.signOutRequested(AccountKind::Byond);
            QTRY_VERIFY(l.cfg.account.empty() && l.asks());
            QCOMPARE(ss14Files(), ss14);
            l.press("dlgguest");
            QVERIFY(guestRemembered());
            QCOMPARE(ss14Files(), ss14);
            QVERIFY(account::loadConfig()->account.empty());
        }
    }

    void anEndedAccountAsksThenGoesOn_data() {
        QTest::addColumn<bool>("guest");
        QTest::newRow("signs in") << false;
        QTest::newRow("plays as a guest") << true;
    }
    void anEndedAccountAsksThenGoesOn() {
        QFETCH(bool, guest);
        putAccount("2020-01-01T00:00:00Z");
        Launcher l;
        QVERIFY(l.window.joinEnabled());
        l.join(kSs14);
        QVERIFY(l.asks() && l.in<QPushButton>("ss14signin")->isVisible());
        QCOMPARE(l.in<QLineEdit>("ss14username")->text(), QString("Someone"));
        QVERIFY2(l.error().contains("sign-in has ended"), qPrintable(l.error()));
        QCOMPARE(joins(), 0);
        if (guest) {
            l.press("ss14dlgguest");
            QVERIFY(!QFile::exists(at(".fugue/opendream/ss14-account")));
            QVERIFY(guestRemembered(AccountKind::Ss14));
        } else
            l.ss14("Someone", kPassword);
        QTRY_COMPARE(l.ended, QStringList{kSs14});
        QVERIFY(!l.asks());
        nothingStarts(1);
        // Opened from the button it says the same without a join.
        putAccount("2020-01-01T00:00:00Z");
        QVERIFY(rememberGuest(false, nullptr, AccountKind::Ss14));
        l.refresh();
        l.window.showSignIn(AccountKind::Ss14);
        QCOMPARE(l.error(), QString("This sign-in has ended. Sign in again to play as Someone."));
        l.ss14("Someone", kPassword);
        QTRY_VERIFY(!l.asks());
        nothingStarts(1);
    }
    void aByondJoinAsksThenGoesOn_data() {
        QTest::addColumn<QString>("press");
        QTest::newRow("saved identity") << "signin";
        QTest::newRow("guest") << "dlgguest";
    }
    void aByondJoinAsksThenGoesOn() {
        QFETCH(QString, press);
        putAccount("2999-01-01T00:00:00Z");  // no help here
        Launcher l;
        l.join(kByond);
        QVERIFY(l.asks() && l.in<QPushButton>("signin")->isVisible());
        QCOMPARE(l.window.signInErrorText(), QString("Sign in, or play as a guest, to join c."));
        l.in<QComboBox>("username")->setEditText("Some Key");
        l.press(qPrintable(press));
        QTRY_COMPARE(l.ended, QStringList{kByond});
        QCOMPARE(account::loadConfig()->account, std::string(press == "signin" ? "Some Key" : ""));
        nothingStarts(1);
    }

    // Every way into a server asks for the account that server needs, and for no other.
    void everyWayInAsksTheSame_data() {
        QTest::addColumn<QString>("addr");
        QTest::addColumn<QString>("is");
        QTest::addColumn<bool>("link");
        QTest::addColumn<bool>("starts");
        for (const char* addr : {kByond, kSs14})
            for (const char* is : {"none", "guest", "signed in", "ended", "held"})
                for (bool link : {false, true}) {
                    if (addr == kSs14 && !qstrcmp(is, "held")) continue;
                    QTest::addRow("%s, %s, %s", addr == kSs14 ? "SS14" : "BYOND", is, link ? "link" : "button")
                        << addr << is << link << (!qstrcmp(is, "guest") || !qstrcmp(is, "signed in"));
                }
    }
    void everyWayInAsksTheSame() {
        QFETCH(QString, addr);
        QFETCH(QString, is);
        QFETCH(bool, link);
        QFETCH(bool, starts);
        const bool ss14 = addr == kSs14;
        putState(ss14 ? AccountKind::Ss14 : AccountKind::Byond, is);
        Launcher l;
        if (is == "held") {
            l.window.setAutoSignIn(false);
            l.window.holdSignIn();
            l.window.signInDialog()->close();
        }
        if (link)
            emit l.window.joinRequested(addr, false, {});
        else
            l.join(qPrintable(addr));
        QCOMPARE(l.asks(), !starts);
        if (!starts) {
            QVERIFY(l.in<QPushButton>(ss14 ? "ss14signin" : "signin")->isVisible());
            nothingStarts(0);
            l.press(ss14 ? "ss14dlgguest" : "dlgguest");
        }
        QTRY_COMPARE(l.ended, QStringList{addr});
        QVERIFY(!l.asks());
        nothingStarts(1);
    }

    // The rows under the list, with the accounts' files.
    void oneRowLeavesTheOther() {
        putState(AccountKind::Byond, "signed in");
        putState(AccountKind::Ss14, "signed in");
        Launcher l;
        const QByteArray settings = get(".fugue/pager.json"), ss14 = get(".fugue/opendream/ss14-account");
        auto press = [&](const char* name) { l.window.findChild<QPushButton*>(name)->click(); };
        press("ss14account");
        QTRY_VERIFY(!QFile::exists(at(".fugue/opendream/ss14-account")));
        QTRY_VERIFY(l.window.findChild<QWidget*>("ss14notsignedin")->isVisible());
        QCOMPARE(l.window.accountText(), QString("Some Key"));
        QCOMPARE(get(".fugue/pager.json"), settings);
        QVERIFY(QFile::exists(at(".fugue/identity-somekey")) && !l.asks());
        press("ss14guest");
        QVERIFY(guestRemembered(AccountKind::Ss14) && !guestRemembered());
        QCOMPARE(l.window.accountText(AccountKind::Ss14), QString("Playing as a guest"));
        QCOMPARE(get(".fugue/pager.json"), settings);

        put(".fugue/opendream/ss14-account", ss14);
        QVERIFY(rememberGuest(false, nullptr, AccountKind::Ss14));
        l.refresh();
        press("account");
        QTRY_VERIFY(l.window.findChild<QWidget*>("notsignedin")->isVisible());
        QCOMPARE(l.window.accountText(AccountKind::Ss14), QString("Someone"));
        QCOMPARE(get(".fugue/opendream/ss14-account"), ss14);
        QVERIFY(account::loadConfig()->account.empty());
    }
    void aLongNameDoesNotWidenIt() {
        Launcher l;
        const QString name(300, 'W');
        auto fits = [&] {
            QCoreApplication::processEvents();
            for (const char* n : {"signinmsg", "ss14signinmsg", "signinnote", "ss14signinnote"}) {
                auto* label = l.in<QLabel>(n);
                if (label->isVisible() && label->fontMetrics().horizontalAdvance(label->text()) > 400)
                    QVERIFY(label->height() >= label->heightForWidth(label->width()));
            }
            QCOMPARE(l.window.signInDialog()->width(), 440);
        };
        l.window.showSignIn(AccountKind::Byond, "Sign in, or play as a guest, to join " + name + ".");
        fits();
        QVERIFY(l.in<QLabel>("signinmsg")->toolTip().contains(name));
        l.press("ss14choice");
        fits();
        l.window.setSignInError("https://" + name, AccountKind::Ss14);
        fits();
        put(".fugue/opendream/ss14-account",
            "http://127.0.0.1:1/\n" + name.toUtf8() + "\nid\n2020-01-01T00:00:00Z\ntoken\n");
        l.refresh();
        l.window.showSignIn(AccountKind::Ss14);
        fits();
        put(".fugue/opendream/ss14-account",
            "http://127.0.0.1:1/\n" + name.toUtf8() + "\nid\n2999-01-01T00:00:00Z\ntoken\n");
        l.refresh();
        l.window.showSignIn(AccountKind::Ss14);
        fits();
        // A saved identity with such a name, and the account in use.
        l.cfg.account = name.toStdString();
        l.refresh();
        l.window.showSignIn();
        fits();
        l.window.showSignIn(AccountKind::Byond, "Short.");
        fits();
        // A width the player gave it stays.
        l.window.signInDialog()->resize(600, l.window.signInDialog()->height());
        l.window.setSignInError("https://" + name);
        QCOMPARE(l.window.signInDialog()->width(), 600);
    }
    // Signing in takes away what was said for want of an account, and nothing about a game.
    void theStatusLineAfterASignIn() {
        Launcher l;
        l.join(kSs14);
        QVERIFY(l.window.statusText().startsWith("Sign in"));
        l.press("ss14dlgguest");
        QTRY_COMPARE(l.ended.size(), 1);
        QVERIFY2(!l.window.statusText().startsWith("Sign in"), qPrintable(l.window.statusText()));
        l.window.setClientRunning(true);
        l.window.showSignIn(AccountKind::Ss14);
        l.ss14("Someone", kPassword);
        QTRY_VERIFY(!l.asks());
        QCOMPARE(l.window.statusText(), QString("The game is running."));
        l.window.setClientRunning(false);
        l.window.setAccountStatus("Sign in to play here.");
        l.window.showSignIn(AccountKind::Ss14);
        l.ss14("Someone", kPassword);
        QTRY_VERIFY(!l.asks());
        QCOMPARE(l.window.statusText(), QString());
    }

    // The server wants an account (the program's exit code 10).
    void aRefusedGuestIsAsked() {
        put("exit", "10");
        putState(AccountKind::Ss14, "guest");
        Launcher l;
        l.join(kSs14);
        QTRY_VERIFY(l.asks());
        QCOMPARE(l.error(), QString("This server only lets in players with an account."));
        QCOMPARE(joins(), 1);
        put("exit", "0");
        l.ss14("Someone", kPassword);
        QTRY_COMPARE(l.ended.size(), 2);
        nothingStarts(2);
    }
    // The game found out that the sign-in has ended (the program's exit code 13).
    void aSignInThatEndsDuringTheJoin_data() {
        QTest::addColumn<bool>("guest");
        QTest::newRow("signs in") << false;
        QTest::newRow("plays as a guest") << true;
    }
    void aSignInThatEndsDuringTheJoin() {
        QFETCH(bool, guest);
        put("exit", "13");
        putState(AccountKind::Ss14, "signed in");
        const QByteArray settings = get(".fugue/pager.json");
        Launcher l;
        l.join(kSs14);
        QVERIFY(!l.asks());
        QTRY_VERIFY(l.asks());
        QVERIFY(l.in<QPushButton>("ss14signin")->isVisible());
        QCOMPARE(l.error(), QString("Your Space Station 14 sign-in has ended. Sign in again to join this server."));
        QCOMPARE(l.window.accountText(AccountKind::Ss14), QString("Someone, sign-in ended"));
        QVERIFY(l.in<QPushButton>("ss14dlgguest")->isEnabled());
        QCOMPARE(joins(), 1);
        put("exit", "0");
        guest ? l.press("ss14dlgguest") : l.ss14("Someone", kPassword);
        QTRY_COMPARE(l.ended, (QStringList{kSs14, kSs14}));
        QVERIFY(!l.asks());
        nothingStarts(2);
        QCOMPARE(guestRemembered(AccountKind::Ss14), guest);
        QCOMPARE(get("helper.args").split('\n').at(guest ? 1 : 2).contains(" --account none -- "), guest);
        QCOMPARE(get(".fugue/pager.json"), settings);
    }
    void otherEndsAskNothing_data() {
        QTest::addColumn<QString>("addr");
        QTest::addColumn<QString>("end");
        for (const char* end : {"10", "11", "12", "13"}) QTest::addRow("BYOND, %s", end) << kByond << end;
        for (const char* end : {"0", "1", "11", "12"}) QTest::addRow("SS14, %s", end) << kSs14 << end;
        QTest::addRow("SS14, a signal with the number 13") << kSs14 << "crash";
    }
    void otherEndsAskNothing() {
        QFETCH(QString, addr);
        QFETCH(QString, end);
        put("exit", end.toUtf8());
        putState(AccountKind::Byond, "signed in");
        putState(AccountKind::Ss14, "signed in");
        Launcher l;
        l.join(qPrintable(addr));
        QTRY_COMPARE(l.ended, QStringList{addr});
        QVERIFY(!l.asks());
        nothingStarts(1);
    }
    void closingTheWindowDropsTheJoin() {
        for (const char* how : {"cancel", "close", "close during the attempt"}) {
            init();
            put("exit", "10");
            putState(AccountKind::Ss14, "guest");
            Launcher l;
            l.join(kSs14);
            QTRY_VERIFY2(l.asks(), how);
            if (how == QByteArray("cancel"))
                l.press("ss14signincancel");
            else if (how == QByteArray("close"))
                l.window.signInDialog()->close();
            else {
                put("slow", "");
                l.ss14("Someone", kPassword);
                l.window.signInDialog()->close();
            }
            if (!l.busy()) {
                l.window.showSignIn(AccountKind::Ss14);
                l.ss14("Someone", kPassword);
            }
            QTRY_COMPARE(ss14AccountName(), std::string("Someone"));
            QTRY_VERIFY(!l.busy());
            nothingStarts(1);
        }
    }
    void aGuestIsNotSentBackToThatServer() {
        put("exit", "10");
        putState(AccountKind::Ss14, "guest");
        Launcher l;
        l.join(kSs14);
        QTRY_VERIFY(l.asks());
        l.press("ss14dlgguest");
        QVERIFY(!l.asks() && guestRemembered(AccountKind::Ss14));
        QVERIFY2(l.window.statusText().contains("only lets in players with an account"),
                 qPrintable(l.window.statusText()));
        nothingStarts(1);
    }
    void oneJoinWaitsAtATime() {
        put("exit", "10");
        putState(AccountKind::Ss14, "guest");
        Launcher l;
        l.join(kSs14);
        QTRY_VERIFY(l.asks());
        l.join(kOther);  // a clicked link can come at any time
        QTRY_COMPARE(l.ended.size(), 2);
        put("exit", "0");
        l.ss14("Someone", kPassword);
        QTRY_COMPARE(l.ended, (QStringList{kSs14, kOther, kOther}));
        nothingStarts(3);
    }
    void theOtherAccountDoesNotStartIt() {
        put("exit", "10");
        putState(AccountKind::Ss14, "guest");
        Launcher l;
        l.join(kSs14);
        QTRY_VERIFY(l.asks());
        l.press("choice");
        l.window.submitSignIn("Some Key", "");
        QCOMPARE(l.cfg.account, std::string("Some Key"));
        QVERIFY(!l.asks());
        nothingStarts(1);
        // Nor does it wait on.
        l.window.showSignIn(AccountKind::Ss14);
        l.ss14("Someone", kPassword);
        QTRY_VERIFY(!l.asks());
        nothingStarts(1);
    }
    void aRemovedServerIsNotJoined() {
        put("exit", "10");
        putState(AccountKind::Ss14, "guest");
        Launcher l;
        l.join(kSs14);
        QTRY_VERIFY(l.asks());
        emit l.window.serverRemoved(kSs14);
        l.ss14("Someone", kPassword);
        QTRY_VERIFY(!l.asks());
        nothingStarts(1);
    }
    // A join of the other kind that comes while a sign-in runs gets its turn afterwards.
    void aJoinThatComesDuringASignIn() {
        put("slow", "");
        Launcher l;
        l.window.showSignIn(AccountKind::Ss14);
        l.ss14("Someone", kPassword);
        l.join(kByond);
        QVERIFY(l.in<QPushButton>("ss14signin")->isVisible());
        QTRY_VERIFY(l.in<QPushButton>("signin")->isVisible());
        QCOMPARE(ss14AccountName(), std::string("Someone"));
        l.press("dlgguest");
        QTRY_COMPARE(l.ended, QStringList{kByond});
    }

    // Another program changes the accounts while the window is open.
    static void waysIn() {
        QTest::addColumn<QString>("how");
        for (const char* how : {"button", "double click", "menu", "link"}) QTest::newRow(how) << how;
    }
    void aSignInThatEndsWhileTheWindowIsOpen_data() { waysIn(); }
    void aSignInThatEndsWhileTheWindowIsOpen() {
        QFETCH(QString, how);
        putAccount("2999-01-01T00:00:00Z");
        Launcher l;
        putAccount("2020-01-01T00:00:00Z");
        l.joinBy(how, kSs14);
        QVERIFY(l.asks() && l.in<QPushButton>("ss14signin")->isVisible());
        QCOMPARE(l.error(), QString("Your Space Station 14 sign-in has ended. Sign in again to join this server."));
        const QString note = l.in<QLabel>("ss14signinnote")->text();
        QVERIFY2(!note.contains("You are signed in"), qPrintable(note));
        QVERIFY(l.in<QPushButton>("ss14dlgguest")->isEnabled());
        QCOMPARE(l.window.accountText(AccountKind::Ss14), QString("Someone, sign-in ended"));
        nothingStarts(0);
        l.press("ss14dlgguest");
        QTRY_COMPARE(l.ended, QStringList{kSs14});
        nothingStarts(1);
    }
    void aSignInRenewedElsewhere_data() { waysIn(); }
    void aSignInRenewedElsewhere() {
        QFETCH(QString, how);
        putAccount("2020-01-01T00:00:00Z");
        Launcher l;
        putAccount("2999-01-01T00:00:00Z");
        l.joinBy(how, kSs14);
        QVERIFY(!l.asks());
        QTRY_COMPARE(l.ended, QStringList{kSs14});
        nothingStarts(1);
        QVERIFY(!l.asks());
        QCOMPARE(l.window.accountText(AccountKind::Ss14), QString("Someone"));
    }
    void comingToTheFront() {
        putAccount("2999-01-01T00:00:00Z");
        Launcher l;
        for (int i = 0; i < 60; i++) {
            account::Server more;
            more.name = more.addr = "127.0.0.1:" + std::to_string(8000 + i);
            l.cfg.servers.push_back(more);
        }
        l.refresh();
        auto* list = l.window.findChild<QListWidget*>("servers");
        l.window.selectBookmark(5);
        list->verticalScrollBar()->setValue(20);
        l.window.showSignIn(AccountKind::Ss14, "Because.");
        l.in<QLineEdit>("ss14username")->setText("Half a na");
        l.in<QLineEdit>("ss14password")->setText("half");
        const int before = l.refreshed;
        const auto asItWas = [&] {
            return l.refreshed == before && l.asks() && list->currentRow() == 5 &&
                   list->verticalScrollBar()->value() == 20 && l.in<QLineEdit>("ss14username")->text() == "Half a na" &&
                   l.in<QLineEdit>("ss14password")->text() == "half" && l.error() == "Because.";
        };
        QSignalSpy wanted(&l.window, &PagerWindow::stateWanted);
        const auto comes = [&] {
            emit qApp->applicationStateChanged(Qt::ApplicationInactive);
            QCOMPARE(wanted.count(), 0);
            emit qApp->applicationStateChanged(Qt::ApplicationActive);
            QCOMPARE(wanted.count(), 1);
            wanted.clear();
        };
        QVERIFY(list->verticalScrollBar()->maximum() > 20);
        comes();
        QCOMPARE(l.window.accountText(AccountKind::Ss14), QString("Someone"));
        QVERIFY(asItWas());
        putAccount("2020-01-01T00:00:00Z");
        comes();
        QCOMPARE(l.window.accountText(AccountKind::Ss14), QString("Someone, sign-in ended"));
        QVERIFY(l.window.checklistText().contains("the sign-in has ended on 2020-01-01"));
        QVERIFY(l.in<QPushButton>("ss14dlgguest")->isEnabled());
        QVERIFY(asItWas());
        // It asks nothing, and closing the Sign in window does not open it again.
        l.press("ss14signincancel");
        QVERIFY(QFile::remove(at(".fugue/opendream/ss14-account")));
        comes();
        QVERIFY(l.window.findChild<QWidget*>("ss14notsignedin")->isVisible());
        nothingStarts(0);
        QVERIFY(!l.asks());
        QCOMPARE(l.refreshed, before);
    }

    void aJoinDuringASignOut_data() { waysIn(); }
    void aJoinDuringASignOut() {
        QFETCH(QString, how);
        put("slow", "");
        putState(AccountKind::Ss14, "signed in");
        putState(AccountKind::Byond, "signed in");
        Launcher l;
        const auto quiet = [&] {
            for (QWidget* w : l.window.findChildren<QWidget*>()) {
                auto* a = qobject_cast<QLabel*>(w);
                auto* b = qobject_cast<QAbstractButton*>(w);
                const QString text = w->toolTip() + (a ? a->text() : "") + (b ? b->text() : "");
                if (text.contains("Signing in")) return false;
            }
            for (const char* n : {"ss14signinlink", "ss14guest", "ss14account"})
                if (l.window.findChild<QPushButton*>(n)->isEnabled()) return false;
            return l.row("ss14accountrow") == QString("Space Station 14 Signing out\u2026") &&
                   l.window.signingOut(AccountKind::Ss14);
        };
        l.window.findChild<QPushButton*>("ss14account")->click();
        QVERIFY2(quiet(), qPrintable(l.row("ss14accountrow")));
        l.joinBy(how, kSs14);
        QVERIFY(!l.asks() && quiet());
        QCOMPARE(l.window.statusText(), QString("Signing out of Space Station 14 first\u2026"));
        QCOMPARE(l.window.gameNoteText(), l.window.statusText());
        if (how != "link") QCOMPARE(l.window.joinBlockerText(), QString("Signing out of Space Station 14\u2026"));
        // Half way: the file is gone, the service has not answered.
        QTRY_VERIFY(!QFile::exists(at(".fugue/opendream/ss14-account")));
        emit qApp->applicationStateChanged(Qt::ApplicationActive);
        QVERIFY(!l.asks() && quiet());
        QCOMPARE(joins(), 0);
        QTRY_VERIFY(l.asks());
        QVERIFY(l.in<QPushButton>("ss14signin")->isVisible());
        QVERIFY(l.error().startsWith("Sign in, or play as a guest, to join "));
        QCOMPARE(l.row("ss14accountrow"),
                 QString("Space Station 14 <b>Not signed in</b> | Sign in \u00b7 Play as guest"));
        nothingStarts(0);
        l.press("ss14dlgguest");
        QTRY_COMPARE(l.ended, QStringList{kSs14});
        nothingStarts(1);
    }
    void aByondJoinIsNotHeldUpByTheOtherSignOut() {
        put("slow", "");
        putState(AccountKind::Ss14, "signed in");
        putState(AccountKind::Byond, "signed in");
        Launcher l;
        l.window.findChild<QPushButton*>("ss14account")->click();
        l.join(kByond);
        QTRY_COMPARE(l.ended, QStringList{kByond});
        QVERIFY(l.window.signingOut(AccountKind::Ss14));
        QTRY_VERIFY(!l.window.signingOut(AccountKind::Ss14));
        nothingStarts(1);
        QVERIFY(!l.asks());
    }
    void aByondJoinDuringItsOwnSignOut() {
        putState(AccountKind::Byond, "signed in");
        Launcher l;
        emit l.window.signOutRequested(AccountKind::Byond);
        QVERIFY(l.window.signingOut(AccountKind::Byond));
        l.join(kByond);
        QVERIFY(!l.asks());
        QTRY_VERIFY(l.asks());
        QCOMPARE(l.window.signInErrorText(), QString("Sign in, or play as a guest, to join c."));
        nothingStarts(0);
    }
    // A join waits for a sign-out, and is dropped or not before that ends.
    void theWaitForASignOutIsOver_data() {
        QTest::addColumn<QString>("how");
        for (const char* how : {"removed", "the other window closed", "another message"}) QTest::newRow(how) << how;
    }
    void theWaitForASignOutIsOver() {
        QFETCH(QString, how);
        put("slow", "");
        putState(AccountKind::Ss14, "signed in");
        Launcher l;
        l.window.findChild<QPushButton*>("ss14account")->click();
        l.join(kSs14);
        const QString waits = "Signing out of Space Station 14 first\u2026", other = "Something else.";
        QCOMPARE(l.window.statusText(), waits);
        if (how == "removed") {
            emit l.window.serverRemoved(kSs14);
            QCOMPARE(l.window.statusText(), QString());
            l.cfg.remove(kSs14);
            l.refresh();
        } else if (how == "the other window closed") {
            l.window.showSignIn();
            l.press("signincancel");
            QCOMPARE(l.window.statusText(), waits);
        } else
            l.window.setStatus(other);
        QTRY_VERIFY(!l.window.signingOut(AccountKind::Ss14));
        QTest::qWait(100);
        QCOMPARE(l.window.statusText(), how == "another message" ? other : QString());
        QCOMPARE(l.asks(), how != "removed");
        if (l.asks()) QVERIFY(l.in<QPushButton>("ss14signin")->isVisible());
        nothingStarts(0);
    }
    // The question is open, and the account comes back by another way.
    void theQuestionSettledElsewhere_data() {
        QTest::addColumn<QString>("typed");
        QTest::newRow("nothing typed") << "";
        QTest::newRow("half a name") << "Half a na";
    }
    void theQuestionSettledElsewhere() {
        QFETCH(QString, typed);
        putAccount("2020-01-01T00:00:00Z");
        Launcher l;
        l.join(kSs14);
        QCOMPARE(l.error(), QString("Your Space Station 14 sign-in has ended. Sign in again to join this server."));
        if (!typed.isEmpty()) l.in<QLineEdit>("ss14username")->setText(typed);
        l.in<QLineEdit>("ss14password")->setText("half");
        const QString name = l.in<QLineEdit>("ss14username")->text();
        putAccount("2999-01-01T00:00:00Z");
        emit qApp->applicationStateChanged(Qt::ApplicationActive);
        QCOMPARE(l.error(), QString());
        QVERIFY(l.in<QLabel>("ss14signinnote")->text().startsWith("You are signed in as Someone."));
        QVERIFY(l.asks() && l.in<QLineEdit>("ss14username")->text() == name &&
                l.in<QLineEdit>("ss14password")->text() == "half");
        nothingStarts(0);
        l.press("ss14signincancel");
        l.join(kSs14);
        QTRY_COMPARE(l.ended, QStringList{kSs14});
        nothingStarts(1);
    }
    // What a failed attempt said stays.
    void anErrorIsNotSettledElsewhere() {
        putAccount("2020-01-01T00:00:00Z");
        Launcher l;
        l.join(kSs14);
        l.ss14("Someone", "wrong");
        QTRY_COMPARE(l.error(), QString("Invalid login credentials."));
        putAccount("2999-01-01T00:00:00Z");
        emit qApp->applicationStateChanged(Qt::ApplicationActive);
        QCOMPARE(l.error(), QString("Invalid login credentials."));
    }
    // A join that comes during a sign-in to its own account, which then fails: the window is open for it from there on.
    void aJoinDuringASignInThatFails() {
        put("slow", "");
        Launcher l;
        l.window.showSignIn(AccountKind::Ss14);
        l.ss14("Someone", "wrong");
        l.join(kSs14);
        QTRY_COMPARE(l.error(), QString("Invalid login credentials."));
        l.press("ss14signincancel");
        l.window.showSignIn(AccountKind::Ss14);
        l.ss14("Someone", kPassword);
        QTRY_VERIFY(!l.asks() && !l.busy());
        nothingStarts(0);
    }
    void whatIsSaidAfterASignOut_data() {
        QTest::addColumn<QByteArray>("end");
        QTest::addColumn<bool>("down");
        QTest::addColumn<bool>("join");
        QTest::addColumn<QString>("said");
        const QString silence =
            "Signed out on this computer, but the account service could not be told: Cannot reach 127.0.0.1. The "
            "sign-in stays valid there until ";
        QTest::newRow("told") << QByteArray("2999-01-01T00:00:00Z") << false << false << "";
        QTest::newRow("told, a join waits") << QByteArray("2999-01-01T00:00:00Z") << false << true << "";
        QTest::newRow("down") << QByteArray("2999-01-01T00:00:00Z") << true << false << silence + "2999-01-01.";
        QTest::newRow("down, a join waits")
            << QByteArray("2999-01-01T00:00:00Z") << true << true << silence + "2999-01-01.";
        QTest::newRow("down, no end known") << QByteArray("?") << true << false << silence + "it runs out.";
        QTest::newRow("down, ended") << QByteArray("2020-01-01T00:00:00Z") << true << false << "";
    }
    void whatIsSaidAfterASignOut() {
        QFETCH(QByteArray, end);
        QFETCH(bool, down);
        QFETCH(bool, join);
        QFETCH(QString, said);
        if (down) put("down", "");
        putAccount(end.constData());
        Launcher l;
        emit l.window.signOutRequested(AccountKind::Ss14);
        if (join) l.join(kSs14);
        QTRY_VERIFY(!l.window.signingOut(AccountKind::Ss14));
        QCOMPARE(l.window.statusText(), said);
        QCOMPARE(l.asks(), join);
        QVERIFY(!QFile::exists(at(".fugue/opendream/ss14-account")));
        QCOMPARE(l.window.logText().contains("Cannot reach"), down);
        // The next sign-in settles it.
        if (!join) l.window.showSignIn(AccountKind::Ss14);
        l.ss14("Someone", kPassword);
        QTRY_VERIFY(!l.asks());
        QVERIFY(!l.window.statusText().contains("account service"));
    }

    // The game ran as a guest, and the player has signed in since: nothing to ask.
    void aGuestIsRefusedAfterASignIn_data() {
        QTest::addColumn<QString>("ran");
        QTest::addColumn<bool>("asks");
        QTest::newRow("as a guest") << "guest" << false;
        QTest::newRow("with an account") << "signed in" << true;
    }
    void aGuestIsRefusedAfterASignIn() {
        QFETCH(QString, ran);
        QFETCH(bool, asks);
        putState(AccountKind::Ss14, ran);
        put("exit", "10");
        put("wait", "");
        Launcher l;
        l.join(kSs14);
        QTRY_COMPARE(joins(), 1);
        putState(AccountKind::Ss14, "signed in");
        QVERIFY(QFile::remove(at("wait")));
        QTRY_COMPARE(l.ended, QStringList{kSs14});
        QCOMPARE(l.asks(), asks);
        if (asks)
            QCOMPARE(l.error(), QString("This server only lets in players with an account."));
        else
            QCOMPARE(l.window.statusText(),
                     QString("You are signed in to Space Station 14 now. Join again to play there with your account."));
        nothingStarts(1);
    }

    void clearCache_data() {
        QTest::addColumn<QString>("ss14");
        QTest::addColumn<QString>("service");
        QTest::addColumn<int>("told");  // how often the program was asked to sign out
        QTest::addColumn<QString>("said");
        const QString gone =
            "Signed out on this computer, but the account service could not be told: Cannot reach "
            "127.0.0.1. The sign-in stays valid there until 2999-01-01.";
        QTest::newRow("no account") << "none" << "" << 0 << "";
        QTest::newRow("guest") << "guest" << "" << 0 << "";
        QTest::newRow("signed in") << "signed in" << "" << 1 << "";
        QTest::newRow("a slow service") << "signed in" << "slow" << 1 << "";
        QTest::newRow("no service") << "signed in" << "down" << 1 << gone;
        QTest::newRow("no service, ended") << "ended" << "down" << 1 << "";
    }
    void clearCache() {
        QFETCH(QString, ss14);
        QFETCH(QString, service);
        QFETCH(int, told);
        QFETCH(QString, said);
        if (!service.isEmpty()) put(service, "");
        putState(AccountKind::Ss14, ss14);
        QVERIFY(rememberGuest(true, nullptr, AccountKind::Byond) && rememberGuest(true, nullptr, AccountKind::Ss14));
        put(".fugue/opendream/libraries/A.dll", "123");
        put(".fugue/rsc/ab/abcdef01", "12345");
        const QByteArray settings = get(".fugue/pager.json");
        Launcher l;
        l.window.showPreferences();
        auto* clear = l.window.preferencesDialog()->findChild<QPushButton*>("clearcache");
        int ticks = 0;
        QTimer timer;
        connect(&timer, &QTimer::timeout, [&] { ticks++; });
        timer.setInterval(20);
        timer.start();
        clear->click();
        const bool live = ss14 == "signed in";
        QCOMPARE(l.asked.contains("signs out at the Space Station 14 account service"), live);
        QVERIFY(!l.asked.contains("BYOND"));
        QCOMPARE(l.window.signingOut(AccountKind::Ss14), told > 0);
        QVERIFY(!guestRemembered() && !guestRemembered(AccountKind::Ss14));
        QVERIFY(!QFile::exists(at(".fugue/identity-somekey")));
        if (told) {
            QCOMPARE(l.row("ss14accountrow"), QString("Space Station 14 Signing out\u2026"));
            QVERIFY(!clear->isEnabled());
            l.join(kSs14);
            QVERIFY(!l.asks());
        }
        QTRY_VERIFY(!l.window.signingOut(AccountKind::Ss14));
        if (service == "slow") QVERIFY2(ticks > 10, qPrintable(QString::number(ticks)));
        QCOMPARE(l.asks(), told > 0);
        if (told) QVERIFY(l.error().startsWith("Sign in, or play as a guest, to join "));
        QVERIFY2(l.window.statusText().startsWith("Cleared the cache ("), qPrintable(l.window.statusText()));
        QVERIFY2(l.window.statusText().endsWith(said.isEmpty() ? ")." : said), qPrintable(l.window.statusText()));
        QCOMPARE(int(get("helper.args").count("sign-out")), told);
        QVERIFY(QDir(at(".fugue/opendream")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
        QVERIFY(QDir(at(".fugue/opendream")).exists());  // its lock is on the folder (opendream/opendream.cpp)
        QVERIFY(!QFile::exists(at(".fugue/rsc/ab/abcdef01")));
        QCOMPARE(get(".fugue/pager.json"), settings);
        nothingStarts(0);
    }

    void preferences_data() {
        QTest::addColumn<QString>("byond");
        QTest::addColumn<QString>("ss14");
        QTest::addColumn<QStringList>("says");
        QTest::addColumn<int>("saved");
        const QString nobody = "BYOND: Not signed in.", key = "BYOND: Signed in as Some Key.",
                      none = "Space Station 14: not signed in.";
        QTest::newRow("neither") << "none" << "none" << QStringList{nobody, none} << 0;
        QTest::newRow("BYOND") << "signed in" << "none" << QStringList{key, none} << 1;
        QTest::newRow("SS14") << "none" << "signed in"
                              << QStringList{nobody, "Space Station 14: Someone, signed in until 2999-01-01."} << 1;
        QTest::newRow("both") << "signed in" << "signed in"
                              << QStringList{key, "Space Station 14: Someone, signed in until 2999-01-01."} << 2;
        QTest::newRow("SS14 ended") << "none" << "ended"
                                    << QStringList{nobody,
                                                   "Space Station 14: Someone, the sign-in has ended on 2020-01-01."}
                                    << 1;
        QTest::newRow("guests") << "guest" << "guest"
                                << QStringList{"BYOND: Playing as a guest.", "Space Station 14: playing as a guest."}
                                << 0;
        QTest::newRow("handed over") << "none" << "token"
                                     << QStringList{nobody, "Space Station 14: the one Fugue was started with."} << 0;
        QTest::newRow("without SS14") << "signed in" << "" << QStringList{"Signed in as Some Key."} << 1;
    }
    void preferences() {
        QFETCH(QString, byond);
        QFETCH(QString, ss14);
        QFETCH(QStringList, says);
        QFETCH(int, saved);
        if (byond != "signed in") QVERIFY(QFile::remove(at(".fugue/identity-somekey")));
        putState(AccountKind::Byond, byond);
        if (ss14 == "token")
            qputenv("ROBUST_AUTH_TOKEN", kHandedOver);
        else if (ss14.isEmpty())
            qunsetenv("FUGUE_OPENDREAM");
        else
            putState(AccountKind::Ss14, ss14);
        Launcher l;
        l.window.setStyleSheet(l.window.styleSheet() + "QLabel { font-size: 18px; }");  // some have large letters
        l.window.showPreferences();
        const QDialog* d = l.window.preferencesDialog();
        const QString text = d->findChild<QLabel*>("prefsaccount")->text(),
                      cache = d->findChild<QLabel*>("prefscache")->text(),
                      box = d->findChild<QAbstractButton*>("prefsautosignin")->text();
        for (const char* n : {"prefsaccount", "prefscache"}) {
            const auto* label = d->findChild<QLabel*>(n);
            QVERIFY2(label->height() >= label->heightForWidth(label->width()), n);  // nothing is cut off
        }
        const QStringList parts = text.split("\n\n");
        QCOMPARE(parts.size(), says.size());
        for (int i = 0; i < says.size(); i++) QVERIFY2(parts[i].startsWith(says[i]), qPrintable(text));
        QVERIFY(text.contains("never saves your password") && !text.contains(kHandedOver));
        QVERIFY2(saved ? cache.startsWith(QString("Cached: %1 saved sign-in%2,").arg(saved).arg(saved == 1 ? "" : "s"))
                       : cache == "Nothing is cached." || cache.startsWith("Cached: 0 saved sign-ins,"),
                 qPrintable(cache));
        QCOMPARE(box, ss14.isEmpty() ? QString("Sign in automatically when Fugue starts")
                                     : QString("Sign in to BYOND automatically when Fugue starts"));
    }

    // What the player has to know about the account before this one.
    void theOldSignInStaysValid() {
        putState(AccountKind::Ss14, "signed in");
        put("olddown", "");
        Launcher l;
        l.window.showSignIn(AccountKind::Ss14);
        l.ss14("Another", kPassword);
        l.join(kSs14);
        QTRY_COMPARE(l.ended, QStringList{kSs14});
        auto* notice = l.window.findChild<QLabel*>("accountnotice");
        QVERIFY(notice && notice->isVisible());
        QCOMPARE(notice->text(), QString("You are signed in, but the account service could not be told that your old "
                                         "sign-in is over: Cannot reach 127.0.0.1. The old one stays valid there until "
                                         "2031-02-03."));
        QVERIFY(l.window.logText().contains("2031-02-03"));
        QVERIFY(QFile::remove(at("olddown")));
        l.window.showSignIn(AccountKind::Ss14);
        l.ss14("Another", kPassword);
        QTRY_VERIFY(!l.asks());
        QVERIFY(!notice->isVisible());
    }

    void anAccountHandedOver_data() {
        QTest::addColumn<QString>("is");
        for (const char* is : {"none", "guest", "signed in", "ended"}) QTest::newRow(is) << is;
    }
    void anAccountHandedOver() {
        QFETCH(QString, is);
        putState(AccountKind::Ss14, is);
        qputenv("ROBUST_AUTH_TOKEN", kHandedOver);
        Launcher l;
        const QString said = "the one Fugue was started with";
        QCOMPARE(l.row("ss14accountrow"), "Space Station 14 " + said);
        for (const char* n : {"ss14signinlink", "ss14guest", "ss14account"})
            QVERIFY2(!l.window.findChild<QPushButton*>(n)->isEnabled(), n);
        QVERIFY2(l.window.checklistText().contains("Space Station 14: " + said + "\n"),
                 qPrintable(l.window.checklistText()));
        l.joinBy("button", kSs14);
        QCOMPARE(l.window.findChild<QLabel*>("gameaccount")->text(), "Space Station 14 account: " + said);
        QTRY_COMPARE(l.ended, QStringList{kSs14});
        QVERIFY(!l.asks());
        nothingStarts(1);
        QVERIFY(!get("helper.args").contains("--account none"));
        QVERIFY(get("helper.env").contains(kHandedOver));  // that program needs it
        QVERIFY(!l.window.logText().contains(kHandedOver) && !get("helper.args").contains(kHandedOver));
        for (QWidget* w : l.window.findChildren<QWidget*>()) {
            QString text = w->toolTip();
            if (auto* a = qobject_cast<QLabel*>(w)) text += a->text();
            if (auto* a = qobject_cast<QAbstractButton*>(w)) text += a->text();
            if (auto* a = qobject_cast<QLineEdit*>(w)) text += a->text();
            QVERIFY(!text.contains(kHandedOver));
        }
        QVERIFY(!l.window.checklistText().contains(kHandedOver));
    }

    void whatIsAskedAtStart_data() {
        QTest::addColumn<QString>("byond");
        QTest::addColumn<QString>("ss14");
        QTest::addColumn<bool>("asks");
        QTest::newRow("nothing chosen") << "none" << "none" << true;
        QTest::newRow("the identity is gone") << "ended" << "none" << true;
        QTest::newRow("the identity is gone, no SS14") << "ended" << "" << true;
        QTest::newRow("a token, but no SS14") << "none" << "token without" << true;
        QTest::newRow("a token") << "none" << "token" << false;
        QTest::newRow("an SS14 account") << "ended" << "signed in" << false;
        QTest::newRow("an ended SS14 account") << "ended" << "ended" << false;
        QTest::newRow("an SS14 guest") << "ended" << "guest" << false;
        QTest::newRow("a BYOND guest") << "guest" << "none" << false;
        QTest::newRow("a BYOND account") << "signed in" << "none" << false;
    }
    void whatIsAskedAtStart() {
        QFETCH(QString, byond);
        QFETCH(QString, ss14);
        QFETCH(bool, asks);
        putState(AccountKind::Byond, byond);
        if (ss14.startsWith("token")) qputenv("ROBUST_AUTH_TOKEN", kHandedOver);
        if (ss14.isEmpty() || ss14 == "token without")
            qunsetenv("FUGUE_OPENDREAM");
        else if (ss14 != "token")
            putState(AccountKind::Ss14, ss14);
        Launcher l;
        l.window.askAtStart(false);
        QCOMPARE(l.asks(), asks);
        if (byond == "ended" && asks)
            QCOMPARE(l.window.signInErrorText(), QString("Sign in again to play as Not Here."));
    }

    // The window opens for a clicked link: the one question is about that link's server.
    void whatALinkAsks_data() {
        QTest::addColumn<QString>("byond");
        QTest::addColumn<QString>("ss14");
        QTest::addColumn<QString>("link");
        QTest::addColumn<QString>("asks");  // "" = the join starts
        const QString choose = "Sign in, or play as a guest, to join %1.";
        QTest::newRow("nothing chosen") << "none" << "none" << kSs14 << choose.arg("a");
        QTest::newRow("nothing chosen, BYOND") << "none" << "none" << kByond << choose.arg("c");
        QTest::newRow("ended") << "none" << "ended" << kSs14
                               << "Your Space Station 14 sign-in has ended. Sign in again to join this server.";
        QTest::newRow("the identity is gone") << "ended" << "none" << kByond << "Sign in again to play as Not Here.";
        QTest::newRow("to be confirmed") << "held" << "signed in" << kByond << choose.arg("c");
        QTest::newRow("to be confirmed, SS14") << "held" << "none" << kSs14 << choose.arg("a");
        QTest::newRow("to be confirmed, SS14 signed in") << "held" << "signed in" << kSs14 << "";
        QTest::newRow("a guest") << "guest" << "none" << kByond << "";
        QTest::newRow("an SS14 guest") << "none" << "guest" << kSs14 << "";
        QTest::newRow("signed in") << "signed in" << "none" << kByond << "";
        QTest::newRow("a token") << "none" << "token" << kSs14 << "";
    }
    void whatALinkAsks() {
        QFETCH(QString, byond);
        QFETCH(QString, ss14);
        QFETCH(QString, link);
        QFETCH(QString, asks);
        putState(AccountKind::Byond, byond == "held" ? "signed in" : byond);
        if (byond == "held") QVERIFY(setAutoSignIn(false));
        if (ss14 == "token")
            qputenv("ROBUST_AUTH_TOKEN", kHandedOver);
        else
            putState(AccountKind::Ss14, ss14);
        // app/launcher.cpp asks this before there is a window.
        const account::Config cfg = *account::loadConfig();
        const account::Server srv = cfg.servers[size_t(cfg.find(link.toStdString()))];
        const Status st = check(cfg);
        const auto is =
            accountNow(st, accountFor(srv.addr), choiceAtStart(cfg.account, false, guestRemembered(), autoSignIn()));
        QCOMPARE(needsAccount(st, srv, is.state), !asks.isEmpty());

        Launcher l;
        l.window.setAutoSignIn(autoSignIn());
        l.window.askAtStart(false, true);
        QVERIFY(!l.asks());
        l.joinBy("link", link);
        QCOMPARE(l.asks(), !asks.isEmpty());
        if (asks.isEmpty()) {
            QTRY_COMPARE(l.ended, QStringList{link});
            return nothingStarts(1);
        }
        const bool od = link == kSs14;
        QCOMPARE(od ? l.error() : l.window.signInErrorText(), asks);
        nothingStarts(0);
        if (byond == "held" && !od)
            l.press("signin");  // the saved one, confirmed
        else
            l.press(od ? "ss14dlgguest" : "dlgguest");
        QTRY_COMPARE(l.ended, QStringList{link});
        nothingStarts(1);
        QVERIFY(!l.asks());
        // The saved BYOND account still waits after a join elsewhere.
        if (byond == "held" && od) l.join(kByond);
        QCOMPARE(l.asks(), byond == "held" && od);
    }

    void secretsStayInTheWindow() {
        Launcher l;
        l.window.showSignIn(AccountKind::Ss14);
        l.ss14("careful", kPassword);
        QTRY_VERIFY(l.in<QLineEdit>("ss14code")->isVisible());
        l.in<QLineEdit>("ss14code")->setText("123 456");
        l.press("ss14signin");
        QTRY_VERIFY(!l.asks());
        l.window.submitSignIn("Some Key", "byond-word");
        QTRY_VERIFY(!l.window.signInErrorText().isEmpty());
        l.press("signincancel");
        l.join(kSs14);
        QTRY_COMPARE(l.ended.size(), 1);
        const QByteArray args = get("helper.args");
        QVERIFY(args.contains("--user careful --code - "));
        QVERIFY(QFile::remove(at("helper.args")));
        QVERIFY(QFile::remove(at("bin/helper")));  // it knows them
        for (const QByteArray& secret :
             {QByteArray(kPassword), QByteArray("byond-word"), QByteArray("123456"), QByteArray("123 456")}) {
            QVERIFY(!args.contains(secret));
            QVERIFY2(!l.window.logText().contains(secret), qPrintable(l.window.logText()));
            for (QDirIterator it(home_->path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
                 it.hasNext();) {
                const QString path = it.next();
                QFile f(path);
                QVERIFY(f.open(QIODevice::ReadOnly));
                QVERIFY2(!f.readAll().contains(secret), qPrintable(path));
            }
        }
        QVERIFY(QFile::exists(at("helper.env")));
    }
#else
private slots:
    void notHere() { QSKIP("the stubs are shell scripts"); }
#endif
};
FUGUE_TEST_MAIN(PagerSignInDialog)
#include "pager_signindialog_test.moc"
