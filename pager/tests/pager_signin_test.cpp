// pager_signin: the sign-in flow end to end against a fake hub on loopback, with a temp HOME and a synthetic account.
// The fake hub answers the download-key request with a block encoded under the password, or with a refusal.
#include <QtTest>
#include "tests/testmain.h"
#include <QTemporaryDir>
#include "tests/privatefile.h"
#include "account/desc.h"
#include "account/records.h"
#include "account/store.h"
#include "pager/model.h"
#include "pager/signin.h"
#include "pager/tests/fakesigninhub.h"

using namespace fugue;

namespace {
const char* kSid = "0123456789abcdef01234567";
}  // namespace

class PagerSignIn : public QObject {
    Q_OBJECT
    QTemporaryDir home_;
    void writeSid() {
        QDir().mkpath(home_.path() + "/.fugue");
        QFile f(home_.path() + "/.fugue/byond-sid");
        QVERIFY2(f.open(QIODevice::WriteOnly), qPrintable(f.errorString()));
        QCOMPARE(f.write(QByteArray(kSid) + "\n"), qint64(QByteArray(kSid).size() + 1));
    }
private slots:
    void init() {
        QVERIFY(home_.isValid());
        qputenv("HOME", home_.path().toUtf8());
        for (auto v : {"FUGUE_PAGER_CONFIG", "FUGUE_IDENTITY", "FUGUE_BYOND_SID", "FUGUE_KEYTXT", "XDG_STATE_HOME"})
            qunsetenv(v);
        QDir(home_.path()).removeRecursively();
        QDir().mkpath(home_.path());
        writeSid();
    }

    void signInWritesKeyTxtAndIdentity() {
        FakeHub hub;
        hub.password = "correct horse";
        hub.start();
        auto r = pager::signIn("synthetic tester", hub.password, "", hub.addr(), 5000);
        QVERIFY2(r.ok, r.detail.c_str());
        QCOMPARE(r.account, std::string("Synthetic Tester"));  // the hub's casing wins
        // The key file lives in Fugue's own directory, not ~/.byond/cfg.
        QCOMPARE(r.keyTxtPath, (home_.path() + "/.fugue/key.txt").toStdString());
        QVERIFY(!QFile::exists(home_.path() + "/.byond/cfg/key.txt"));
        // The 0x0088 request carries the username as typed and the password hashes.
        QCOMPARE(hub.gotHello, pager::hubHelloPayload());
        ByteSpan pw(reinterpret_cast<const uint8_t*>(hub.password.data()), hub.password.size());
        QCOMPARE(hub.gotRequest,
                 account::buildDownloadKeyRequest("synthetic tester", "dantom", account::pwordCryptLevel2(pw),
                                                  account::pwordCrypt(pw), kSid, hub.nonce));
        // the identity the client reads
        auto a = account::loadAccount("Synthetic Tester");
        QVERIFY(a.has_value());
        QCOMPARE(a->installId, 0x00262781u);
        QCOMPARE(a->innerKey, 0x1badb002u);
        QCOMPARE(a->identity.size(), std::string("Synthetic Tester").size() + 13);
        QVERIFY(isPrivateFile(account::identityPath("Synthetic Tester")));
        QVERIFY(isPrivateFile(r.keyTxtPath));
        // the pager now considers the account ready: a hub server is joinable
        account::Config cfg;
        cfg.account = r.account;
        cfg.servers = account::defaultServers();
        qputenv("FUGUE_CLIENT", QCoreApplication::applicationFilePath().toUtf8());
        auto status = pager::check(cfg);
        QVERIFY(status.hasIdentity);
        QVERIFY(status.hasKey());
        QVERIFY(!pager::blocker(status, cfg.servers[0]));
        qunsetenv("FUGUE_CLIENT");
        // the password is in no file under HOME
        QDirIterator it(home_.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QFile f(it.next());
            QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(f.errorString()));
            QVERIFY2(!f.readAll().contains("correct horse"), qPrintable(f.fileName()));
        }
    }

    void signInReplacesTheBlockInAnExistingKeyTxt() {
        QDir().mkpath(home_.path() + "/.byond");
        QFile f(home_.path() + "/.byond/key.txt");  // an existing ~/.byond/key.txt is the write target
        QVERIFY2(f.open(QIODevice::WriteOnly), qPrintable(f.errorString()));
        f.write("BEGIN KEY Other\nabc\n`\nEND KEY\nBEGIN KEY Synthetic Tester\nstale\n`\nEND KEY\n");
        f.close();
        FakeHub hub;
        hub.password = "pw2";
        hub.start();
        auto r = pager::signIn("Synthetic Tester", hub.password, "", hub.addr(), 5000);
        QVERIFY2(r.ok, r.detail.c_str());
        QCOMPARE(r.keyTxtPath, (home_.path() + "/.byond/key.txt").toStdString());
        QFile g(QString::fromStdString(r.keyTxtPath));
        QVERIFY2(g.open(QIODevice::ReadOnly), qPrintable(g.errorString()));
        QByteArray body = g.readAll();
        QVERIFY(body.startsWith("BEGIN KEY Other\nabc\n`\nEND KEY\nBEGIN KEY Synthetic Tester\n"));
        QVERIFY(!body.contains("stale"));
        QCOMPARE(body.count("BEGIN KEY Synthetic Tester"), 1);
    }

    void wrongPasswordIsPlain() {
        FakeHub hub;
        hub.mode = Mode::Refuse;
        hub.start();
        auto r = pager::signIn("someone", "nope", "", hub.addr(), 5000);
        QVERIFY(!r.ok);
        QCOMPARE(int(r.failure), int(pager::SignInFailure::WrongPassword));
        QCOMPARE(pager::plainSignInMessage(r.failure), std::string("Wrong username or password."));
        QVERIFY(r.detail.find("nope") == std::string::npos);
        QVERIFY(!account::loadAccount("someone"));
    }

    void hubReplyRefusalAndSilentCloseArePlain() {
        {
            FakeHub hub;
            hub.mode = Mode::HubReply;
            hub.start();
            auto r = pager::signIn("someone", "pw", "", hub.addr(), 5000);
            QCOMPARE(int(r.failure), int(pager::SignInFailure::Refused));
            QVERIFY2(r.detail.find("code=7") != std::string::npos && r.detail.find("try later") != std::string::npos,
                     r.detail.c_str());
        }
        {
            FakeHub hub;
            hub.mode = Mode::CloseAfterRequest;
            hub.start();
            auto r = pager::signIn("someone", "pw", "", hub.addr(), 5000);
            QCOMPARE(int(r.failure), int(pager::SignInFailure::NoAnswer));
        }
    }

    void unreachableIsPlain() {
        // a port nobody listens on
        auto s = socket::create(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::bind(s, (sockaddr*)&a, sizeof a);
        socket::Length l = sizeof a;
        ::getsockname(s, (sockaddr*)&a, &l);
        int port = ntohs(a.sin_port);
        socket::close(s);
        auto r = pager::signIn("someone", "pw", "", "127.0.0.1:" + std::to_string(port), 3000);
        QCOMPARE(int(r.failure), int(pager::SignInFailure::Unreachable));
        QCOMPARE(pager::plainSignInMessage(r.failure),
                 std::string("Could not reach BYOND. Check your internet connection and try again."));
        r = pager::signIn("", "pw", "", "127.0.0.1:1", 1000);
        QCOMPARE(int(r.failure), int(pager::SignInFailure::MissingInput));
    }
};
FUGUE_TEST_GUILESS_MAIN(PagerSignIn)
#include "pager_signin_test.moc"
