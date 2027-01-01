// fugue-pager-shot <outdir> [icon]: renders each screen of the pager window offscreen to PNGs and prints their paths. The Sign in
// window is there as it opens, which is its smallest size, and wider (-wide).
// Forces QT_QPA_PLATFORM=offscreen and points HOME at a fresh temporary directory holding synthetic state only (a fake
// account, key.txt block, identity and a stub client). No network.
#include <QApplication>
#include <QDir>
#include <QDialog>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QTemporaryDir>
#include <cstdio>
#include <cstdlib>
#include "platform/file.h"
#include "account/store.h"
#include "pager/model.h"
#include "pager/ui/pagerwindow.h"

using namespace fugue;
using namespace fugue::pager;

static void put(const QString& path, const QByteArray& body) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(body) != body.size()) {
        std::fprintf(stderr, "cannot write %s: %s\n", qPrintable(path), qPrintable(f.errorString()));
        std::exit(EXIT_FAILURE);
    }
}

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir home;
    qputenv("HOME", home.path().toUtf8());
    for (auto v : {"FUGUE_PAGER_CONFIG", "FUGUE_IDENTITY", "FUGUE_BYOND_SID", "FUGUE_KEYTXT", "FUGUE_OPENDREAM",
                   "ROBUST_AUTH_TOKEN", "XDG_STATE_HOME"})
        qunsetenv(v);
    QApplication app(argc, argv);
    QString out = argc > 1 ? argv[1] : ".";
    QDir().mkpath(out);
    if (argc > 2) QApplication::setWindowIcon(QIcon(argv[2]));

    put(home.path() + "/bin/fugue", "#!/bin/sh\n");
    if (platform::chmod((home.path() + "/bin/fugue").toUtf8().constData(), 0755) != 0) {
        std::perror("chmod synthetic client");
        return EXIT_FAILURE;
    }
    qputenv("FUGUE_CLIENT", (home.path() + "/bin/fugue").toUtf8());
    put(home.path() + "/.byond/cfg/key.txt", "BEGIN KEY Fake Tester\nsynthetic-line-1\n`\nEND KEY\n");

    account::Config cfg;
    cfg.servers = account::defaultServers();
    account::Server s;
    s.name = "Friday night box";
    s.addr = "10.0.0.5:6000";
    s.lastPlayed = account::Timestamp{1760000000, 0};
    s.lastPrefetch = account::Timestamp{1759000000, 0};
    cfg.servers.push_back(s);

    auto snap = [&](PagerWindow& w, const char* name) {
        w.show();
        app.processEvents();
        QString p = out + "/" + name + ".png";
        w.grab().save(p);
        std::printf("%s\n", p.toUtf8().constData());
    };
    auto snapDialog = [&](QWidget* d, const char* name) {
        app.processEvents();
        QString p = out + "/" + name + ".png";
        d->grab().save(p);
        std::printf("%s\n", p.toUtf8().constData());
    };

    // The Sign in window for both accounts, with a stub for the OpenDream program. Restores the environment it changes.
    auto signInWindow = [&] {
        using enum AccountKind;
        const QString file = home.path() + "/.fugue/opendream/ss14-account";
        auto both = [&](PagerWindow& w, const char* name) {
            QWidget* d = w.signInDialog();
            snapDialog(d, name);
            d->resize(d->minimumWidth() + 200, d->minimumHeight() + 60);
            snapDialog(d, qPrintable(QString(name) + "-wide"));
            d->resize(d->minimumSize());
        };
        put(home.path() + "/bin/helper", "#!/bin/sh\n");
        platform::chmod((home.path() + "/bin/helper").toUtf8().constData(), 0755);
        auto open = [&](PagerWindow& w, const account::Config& c, AccountKind kind, const QString& why = {}) {
            w.setState(c, check(c));
            w.show();
            w.showSignIn(kind, why);
        };
        account::Config nobody = cfg;
        account::Server od;
        od.name = "Dream station", od.addr = "ss14://10.0.0.6:1212";
        nobody.servers.push_back(od);
        {
            PagerWindow w;
            open(w, nobody, Byond);
            both(w, "signin-00-without-the-program");
        }
        qputenv("FUGUE_OPENDREAM", (home.path() + "/bin/helper").toUtf8());
        {
            PagerWindow w;
            open(w, nobody, Byond);
            both(w, "signin-01-byond-empty");
            open(w, nobody, Byond, "Sign in, or play as a guest, to join Friday night box.");
            both(w, "signin-02-byond-for-a-join");
            w.setSignInError("Wrong username or password.");
            both(w, "signin-03-byond-wrong-password");
            w.submitSignIn("Fake Tester", "not-a-real-password");
            w.setSigningIn(true);
            both(w, "signin-04-byond-busy");
        }
        {
            account::saveAccount("Fake Tester", account::Account{{1, 2, 3}, 0x262781, 1});
            PagerWindow w;
            open(w, nobody, Byond);
            both(w, "signin-05-byond-saved-identity");
            QFile::remove(QString::fromStdString(account::identityPath("Fake Tester")));
        }
        {
            PagerWindow w;
            open(w, nobody, Ss14);
            both(w, "signin-10-ss14-empty");
            QWidget* d = w.signInDialog();
            auto fill = [&](const char* code) {
                d->findChild<QLineEdit*>("ss14username")->setText("Someone");
                d->findChild<QLineEdit*>("ss14password")->setText("not-a-real-password");
                d->findChild<QLineEdit*>("ss14code")->setText(code);
                d->findChild<QPushButton*>("ss14signin")->click();
            };
            fill("");
            w.setSigningIn(true, Ss14);
            both(w, "signin-11-ss14-busy");
            w.setSigningIn(false, Ss14);
            w.setSignInError("Invalid login credentials.", Ss14);
            both(w, "signin-12-ss14-wrong-password");
            w.setSignInError("Cannot reach account.spacestation14.com.", Ss14);
            both(w, "signin-13-ss14-unreachable");
            fill("");
            w.setSigningIn(true, Ss14);
            w.askForCode("This account needs a two-factor code.", Ss14);
            both(w, "signin-14-ss14-code-asked-for");
            fill("123 456");
            w.setSigningIn(true, Ss14);
            w.askForCode("That two-factor code is wrong or too old.", Ss14);
            both(w, "signin-15-ss14-code-wrong");
        }
        put(file, "http://127.0.0.1:1/\nSomeone\nid\n2020-01-01T00:00:00Z\ntoken\n");
        {
            PagerWindow w;
            open(w, nobody, Ss14);
            both(w, "signin-16-ss14-ended");
            const Status st = check(nobody);
            w.showSignIn(Ss14, QString::fromStdString(plainBlocker(st, od).value_or("")));
            both(w, "signin-17-ss14-ended-for-a-join");
            w.signInDialog()->hide();
            auto* list = w.findChild<QListWidget*>("servers");
            for (int i = 0; i < list->count(); i++)
                if (list->item(i)->text() == "Dream station") {
                    list->setCurrentRow(i);
                    emit list->itemClicked(list->item(i));
                }
            snap(w, "pager-13-ss14-ended");
            const QSize normal = w.size();
            w.resize(w.minimumSizeHint());
            snap(w, "pager-13-ss14-ended-small");
            w.resize(normal);
        }
        put(file, "http://127.0.0.1:1/\nSomeone\nid\n2999-01-01T00:00:00Z\ntoken\n");
        {
            PagerWindow w;
            open(w, nobody, Ss14, "This server only lets in players with an account.");
            both(w, "signin-18-ss14-signed-in");
            w.showSignIn(Byond, "Sign in, or play as a guest, to join " + QString(300, 'w') + ".");
            both(w, "signin-19-byond-long-server-name");
            w.showSignIn(Ss14);
            w.setSignInError("Cannot reach https://" + QString(300, 'w') + ".", Ss14);
            both(w, "signin-20-ss14-long-error");
        }
        QFile::remove(file);
        qunsetenv("FUGUE_OPENDREAM");
    };
    signInWindow();

    // The accounts under the server list, and the page of a server of either kind: normal and at the smallest size.
    auto accountRows = [&] {
        const QString ss14File = home.path() + "/.fugue/opendream/ss14-account";
        const QString guestByond = home.path() + "/.fugue/qt/pager-guest", guestSs14 = guestByond + "-ss14";
        const std::string longName = "Someone With A Name 32 Letters L";
        account::Config servers = cfg;
        account::Server od, distant;
        od.name = "Dream station", od.addr = "ss14://10.0.0.6:1212";
        distant.name = distant.addr = "a-very-long-host-name-for-a-server.somewhere.in.a.long.domain.example.com:7777";
        servers.servers.push_back(od);
        servers.servers.push_back(distant);
        ServerInfo said;  // by the ss14:// server
        // byond: an account's name, "guest" or ""; ss14: the same, with the end of the sign-in.
        auto shot = [&](const char* name, const std::string& byond, const QByteArray& ss14, const char* end,
                        const char* server, bool program = true, bool leaving = false) {
            program ? qputenv("FUGUE_OPENDREAM", (home.path() + "/bin/helper").toUtf8()) : qunsetenv("FUGUE_OPENDREAM");
            account::Config c = servers;
            if (byond != "guest") c.account = byond;
            if (!c.account.empty()) {
                account::saveAccount(c.account, account::Account{{1, 2, 3}, 0x262781, 1});
                put(home.path() + "/.byond/cfg/key.txt",
                    "BEGIN KEY " + QByteArray::fromStdString(byond) + "\nsynthetic-line-1\n`\nEND KEY\n");
            }
            if (ss14 == "guest") put(guestSs14, "");
            if (!ss14.isEmpty() && ss14 != "guest")
                put(ss14File, "http://127.0.0.1:1/\n" + ss14 + "\nid\n" + end + "\ntoken\n");
            {
                PagerWindow w;
                w.setGuestChosen(byond == "guest");
                w.setState(c, check(c));
                w.setSigningOut(leaving, AccountKind::Ss14);
                if (!said.text.isEmpty()) w.setServerInfo("ss14://10.0.0.6:1212", said);
                w.show();
                auto* list = w.findChild<QListWidget*>("servers");
                for (int i = 0; server && i < list->count(); i++)
                    if (list->item(i)->text().startsWith(server)) {
                        list->setCurrentRow(i);
                        emit list->itemClicked(list->item(i));
                    }
                snap(w, name);
                w.resize(w.minimumSizeHint());
                snap(w, qPrintable(QString(name) + "-small"));
            }
            QFile::remove(ss14File);
            QFile::remove(guestSs14);
            if (!c.account.empty()) QFile::remove(QString::fromStdString(account::identityPath(c.account)));
        };
        const char *later = "2999-01-01T00:00:00Z", *past = "2020-01-01T00:00:00Z";
        shot("accounts-01-nobody", "", "", later, nullptr);
        shot("accounts-02-byond-only", "Fake Tester", "", later, nullptr);
        shot("accounts-03-ss14-only", "", "Someone", later, nullptr);
        shot("accounts-04-both", "Fake Tester", "Someone", later, nullptr);
        shot("accounts-05-guest-in-both", "guest", "guest", later, nullptr);
        shot("accounts-06-ss14-ended", "Fake Tester", "Someone", past, nullptr);
        shot("accounts-07-long-names", longName, QByteArray::fromStdString(longName), later, "a-very-long");
        shot("accounts-08-long-name-ended", longName, QByteArray::fromStdString(longName), past, "Dream");
        shot("accounts-09-without-the-program", "", "", later, nullptr, false);
        shot("accounts-10-without-the-program-signed-in", "Fake Tester", "", later, "Dream", false);
        shot("server-ss14-1-nobody", "Fake Tester", "", later, "Dream");
        shot("server-ss14-2-guest", "Fake Tester", "guest", later, "Dream");
        shot("server-ss14-3-signed-in", "", "Someone", later, "Dream");
        shot("server-ss14-4-ended", "", "Someone", past, "Dream");
        shot("server-byond-1-nobody", "", "Someone", later, "Friday");
        shot("server-byond-2-guest", "guest", "", later, "Friday");
        shot("server-byond-3-signed-in", "Fake Tester", "", later, "Friday");
        shot("server-ss14-5-signing-out", "Fake Tester", "Someone", later, "Dream", true, true);
        qputenv("ROBUST_AUTH_TOKEN", "synthetic");
        shot("server-ss14-6-handed-over", "Fake Tester", "", later, "Dream");
        qunsetenv("ROBUST_AUTH_TOKEN");
        said = readServerInfo(
            "\"{\\\"name\\\":\\\"The real name of it\\\",\\\"players\\\":12,\\\"soft_max_players\\\":80,"
            "\\\"tags\\\":[\\\"lang:en\\\",\\\"rp:med\\\"]}\"\n"
            "\"{\\\"desc\\\":\\\"A station with <b>markup</b> in its description.\\\",\\\"links\\\":"
            "[{\\\"name\\\":\\\"Wiki\\\",\\\"url\\\":\\\"https://wiki.example/\\\"}]}\"\n",
            {});
        shot("server-ss14-7-says", "", "Someone", later, "Dream");
        said.text += QString(" long").repeated(400);
        said.problem =
            "This server runs version 1.2.3 of its engine, which this Fugue does not know. A newer Fugue may.";
        shot("server-ss14-8-unknown-engine", "", "Someone", later, "Dream");
        qunsetenv("FUGUE_OPENDREAM");
        put(home.path() + "/.byond/cfg/key.txt", "BEGIN KEY Fake Tester\nsynthetic-line-1\n`\nEND KEY\n");
    };
    accountRows();

    // 1. Signed out: the pager, its Sign in window, the plain error texts and the busy state.
    account::Config guest = cfg;
    {
        PagerWindow w;
        w.setState(guest, check(guest));
        snap(w, "pager-1-signed-out");
        w.showSignIn();
        snapDialog(w.signInDialog(), "pager-1b-sign-in-window");
        w.setSignInError("Wrong username or password.");
        snapDialog(w.signInDialog(), "pager-2-sign-in-wrong-password");
        w.setSignInError("Could not reach BYOND. Check your internet connection and try again.");
        snapDialog(w.signInDialog(), "pager-3-sign-in-unreachable");
        w.submitSignIn("Fake Tester", "not-a-real-password");
        w.setSigningIn(true);
        snapDialog(w.signInDialog(), "pager-4-signing-in");
    }
    // 2. guest: the server list; the hub server says why it cannot be joined, in plain words
    {
        PagerWindow w;
        w.setGuestChosen(true);
        w.setState(guest, check(guest));
        snap(w, "pager-5-guest-servers");
        w.submitAddServer("Some.World");
        snap(w, "pager-6-add-server-error");
    }
    // 3. signed in (key.txt block + identity): every server joinable
    cfg.account = "Fake Tester";
    account::saveAccount(cfg.account, account::Account{{1, 2, 3}, 0x262781, 1});
    {
        PagerWindow w;
        w.setState(cfg, check(cfg));
        snap(w, "pager-7-signed-in-servers");
        w.selectBookmark(0);
        QMetaObject::invokeMethod(w.findChild<QListWidget*>("servers"), "itemClicked",
                                  Q_ARG(QListWidgetItem*, w.findChild<QListWidget*>("servers")->item(0)));
        snap(w, "pager-7b-game-tab");
        w.showSignIn();  // signed in already: the window offers the saved sign-in, no password
        snapDialog(w.signInDialog(), "pager-7c-sign-in-saved");
        w.signInDialog()->hide();
        {  // the gear menu, popped at the gear button
            QMenu* m = w.gearMenu();
            m->popup(w.mapToGlobal(QPoint(w.width() - 20, 30)));
            app.processEvents();
            QString p = out + "/pager-7d-gear-menu.png";
            m->grab().save(p);
            std::printf("%s\n", p.toUtf8().constData());
            m->hide();
        }
        {  // Preferences + the Clear cache confirmation (synthetic cache: one resource file)
            put(home.path() + "/.fugue/rsc/ab/abcdef01", QByteArray(150000, 'x'));
            w.showPreferences();
            app.processEvents();
            QString p = out + "/pager-7e-preferences.png";
            w.preferencesDialog()->grab().save(p);
            std::printf("%s\n", p.toUtf8().constData());
            w.setConfirmHook([&](const QString& title, const QString& text) {
                QMessageBox box(QMessageBox::Warning, title, "Remove these cached files?",
                                QMessageBox::Yes | QMessageBox::No, &w);
                box.setInformativeText(text);
                box.setDefaultButton(QMessageBox::No);
                box.show();
                app.processEvents();
                QString q = out + "/pager-7f-clear-cache-confirm.png";
                box.grab().save(q);
                std::printf("%s\n", q.toUtf8().constData());
                return false;
            });
            w.requestClearCache();
            w.preferencesDialog()->hide();
        }
        w.setClientRunning(true);
        snap(w, "pager-8-game-running");
        w.setClientRunning(false);
        w.setStatus("The game closed unexpectedly. Open Details to see why.", true);
        w.appendLog("[pager] client exited (1)");
        snap(w, "pager-9-game-closed");
        // 4. Details: the technical half.
        w.showTab(PagerWindow::SetupTab);
        snap(w, "pager-10-details-setup");
        w.showTab(PagerWindow::LogTab);
        snap(w, "pager-12-details-log");
    }
    return 0;
}
