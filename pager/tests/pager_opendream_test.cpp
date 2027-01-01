// pager_opendream: ss14:// addresses, the join command, and what the helper program tells the player.
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include "pager/cache.h"
#include "pager/launch.h"
#include "pager/model.h"
#include "pager/opendream.h"
#include "platform/file.h"
#include "tests/testmain.h"

using namespace fugue;
using namespace fugue::pager;

class PagerOpenDream : public QObject {
    Q_OBJECT
    QTemporaryDir home_;
    std::string helper_;

    void write(const QString& path, const QByteArray& text) {
        QDir().mkpath(QFileInfo(path).path());
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(text);
    }

private slots:
    void initTestCase() {
        qputenv("HOME", home_.path().toUtf8());
        for (auto v : {"FUGUE_PAGER_CONFIG", "FUGUE_CLIENT", "FUGUE_OPENDREAM", "FUGUE_SS14_AUTH"}) qunsetenv(v);
        helper_ = home_.path().toStdString() + "/bin/helper";
#ifdef WIN32
        helper_ += ".exe";  // what makes it a program there
#endif
    }
    void addresses_data() {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("want");  // empty: refused
        QTest::newRow("bare") << "ss14://game.example" << "ss14://game.example:1212";
        QTest::newRow("port") << " SS14://game.example:1300/ " << "ss14://game.example:1300";
        QTest::newRow("secure") << "ss14s://game.example" << "ss14s://game.example:443";
        QTest::newRow("path") << "ss14s://game.example/dream/" << "ss14s://game.example:443/dream";
        QTest::newRow("ipv6") << "ss14://[::1]" << "ss14://[::1]:1212";
        QTest::newRow("byond") << "byond://h:7777" << "h:7777";
        QTest::newRow("no host") << "ss14://" << "";
        QTest::newRow("no host but a port") << "ss14://:1212" << "";
        QTest::newRow("bad port") << "ss14://h:70000" << "";
        QTest::newRow("space") << "ss14://h x" << "";
        QTest::newRow("newline") << "ss14://h/a\nHost: b" << "";
        QTest::newRow("user part") << "ss14://a@h" << "";
        QTest::newRow("query") << "ss14://h/a?b" << "";
        QTest::newRow("other scheme") << "ss15://h" << "";
    }
    void addresses() {
        QFETCH(QString, in);
        QFETCH(QString, want);
        std::string err;
        const auto r = parseServer(in.toStdString(), &err);
        QCOMPARE(QString::fromStdString(r.value_or("")), want);
        QCOMPARE(err.empty(), !want.isEmpty());
        QCOMPARE(isOpenDream(r.value_or("")), want.startsWith("ss14"));
        if (r) QCOMPARE(QString::fromStdString(*parseServer(*r)), want);
    }
    void whoHelps() {
        const std::string self = home_.path().toStdString() + "/bin/fugue-qt";
        QCOMPARE(openDreamHelper(self, true), self);
        QCOMPARE(openDreamHelper(self, false), std::string());
#ifdef FUGUE_HAVE_OPENDREAM
        QCOMPARE(openDreamHelper(self), self);
#else
        QCOMPARE(openDreamHelper(self), std::string());
#endif
        qputenv("FUGUE_OPENDREAM", QByteArray::fromStdString(helper_));
        const auto unset = qScopeGuard([] { qunsetenv("FUGUE_OPENDREAM"); });
        QCOMPARE(openDreamHelper(self, true), self);  // names nothing
        write(QString::fromStdString(helper_), "x");
#ifndef WIN32                                                   // where the ending alone says it
        QCOMPARE(openDreamHelper(self, false), std::string());  // not a program
#endif
        platform::chmod(helper_.c_str(), 0755);
        QCOMPARE(openDreamHelper(self, true), helper_);
        QCOMPARE(openDreamHelper(self, false), helper_);
    }
    void theBlockerAndTheCommand() {
        account::Config cfg;
        cfg.account = "SomeKey";  // no saved sign-in: that blocks BYOND servers, not these
        account::Server od, byond;
        od.addr = "ss14://h:1212", byond.addr = "h:7777", od.flags = {"--audio", "none"};
        const std::string self = home_.path().toStdString() + "/bin/fugue-qt";
        const CheckOptions opt{true, self};
        std::vector<std::string> argv;
        std::string err;
        Status st = check(cfg, opt);
        st.openDream = openDreamHelper(self, false);  // a build without the mode
        QVERIFY(blocker(st, od));
        QVERIFY(plainBlocker(st, od)->find("OpenDream") != std::string::npos);
        if (openDreamHelper(self).empty()) {
            QVERIFY(blocker(check(cfg, opt), od));
            QVERIFY(!buildCommand(cfg, od, self, {}, &argv, &err));
            QVERIFY(err.find("OpenDream") != std::string::npos);
        }
        st.openDream = openDreamHelper(self, true);
        QVERIFY(!blocker(st, od));
        QVERIFY(blocker(st, byond));

        // Nothing of the BYOND account is in it.
        const std::vector<std::string> game{self, "client", "--connect", "{address}", "--audio", "none", "--fps"};
        std::vector<std::string> want{
            self, "opendream", "--join", od.addr, "--files", home_.path().toStdString() + "/.fugue/opendream", "--"};
        want.insert(want.end(), game.begin(), game.end());
        QCOMPARE(openDreamCommand(self, od.addr, game), want);
        if (!openDreamHelper(self).empty()) {
            QVERIFY(!blocker(check(cfg, opt), od));
            QVERIFY(buildCommand(cfg, od, self, {"--fps"}, &argv, &err));
            QCOMPARE(argv, want);
        }
        // Another program gets the same arguments.
        write(QString::fromStdString(helper_), "x");
        platform::chmod(helper_.c_str(), 0755);
        qputenv("FUGUE_OPENDREAM", QByteArray::fromStdString(helper_));
        const auto unset = qScopeGuard([] { qunsetenv("FUGUE_OPENDREAM"); });
        QVERIFY(!blocker(check(cfg, opt), od));
        QVERIFY(buildCommand(cfg, od, self, {"--fps"}, &argv, &err));
        want[0] = helper_;
        QCOMPARE(argv, want);

        // A guest plays as one, whatever is left of an account. The program reads its options in pairs, up to the `--`.
        const QString account = home_.path() + "/.fugue/opendream/ss14-account";
        const auto clean = qScopeGuard([&] {
            QFile::remove(account);
            rememberGuest(false, nullptr, AccountKind::Ss14);
            qunsetenv("ROBUST_AUTH_TOKEN");
        });
        std::vector<std::string> guest = want;
        guest.insert(std::ranges::find(guest, "--"), {"--account", "none"});
        const auto now = [&] { return buildCommand(cfg, od, self, {"--fps"}, &argv, &err) ? argv : want; };
        write(account, "http://127.0.0.1:1/\nSomeone\nid\n2020-01-01T00:00:00Z\ntoken\n");
        QVERIFY(rememberGuest(true, nullptr, AccountKind::Ss14));
        QCOMPARE(now(), guest);
        qputenv("ROBUST_AUTH_TOKEN", "x");
        QCOMPARE(now(), want);
        qunsetenv("ROBUST_AUTH_TOKEN");
        write(account, "http://127.0.0.1:1/\nSomeone\nid\n2999-01-01T00:00:00Z\ntoken\n");
        QCOMPARE(now(), want);
    }
    void whatItSays() {
        QCOMPARE(openDreamError("Fugue may join 127.0.0.1:1\nfugue_opendream: cannot reach h\nmore\n"),
                 std::string("Cannot reach h."));
        QCOMPARE(openDreamError("fugue_opendream: This is not an OpenDream server."),
                 std::string("This is not an OpenDream server."));
        QCOMPARE(openDreamError("the game closed\n"), std::string());
    }
    void theAccountAndTheCache() {
        const QString dir = home_.path() + "/.fugue/opendream/";
        QVERIFY(ss14AccountName().empty());
        write(dir + "ss14-account", "https://auth.example/\nSomeone\nid\n2030-01-01T00:00:00Z\ntoken\n");
        write(dir + "0086294e", "12345");
        write(dir + "libraries/A.dll", "123");
        QCOMPARE(ss14AccountName(), std::string("Someone"));
        const std::string text = describeClearCache(planClearCache());
        QVERIFY(text.find("Saved SS14 sign-in for Someone") != std::string::npos);
        QVERIFY(text.find("Files of OpenDream servers \xe2\x80\x94 8 bytes in 2 files") != std::string::npos);
        std::string err;
        clearCache(&err);
        QCOMPARE(err, std::string());
        // The account is left for the sign-out that ui/accountcontrol.h has for it.
        QCOMPARE(QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList{"ss14-account"});
    }
};
FUGUE_TEST_APPLESS_MAIN(PagerOpenDream)
#include "pager_opendream_test.moc"
